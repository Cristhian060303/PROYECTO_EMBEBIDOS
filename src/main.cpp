#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

#include <Adafruit_SSD1306.h>
#include <DHT.h>
#include <AceButton.h>
using namespace ace_button;

// ---------------- OLED ----------------
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 32
#define OLED_RESET -1
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// ---------------- Pines ----------------
#define SensorPin 34
#define DHTPin 14
#define RelayPin 25
#define wifiLed 2
#define RelayButtonPin 32
#define ModeSwitchPin 33
#define BuzzerPin 26
#define ModeLed 15

// ---------------- DHT ----------------
#define DHTTYPE DHT11
DHT dht(DHTPin, DHTTYPE);

// ---------------- Botones ----------------
ButtonConfig config1;
AceButton button1(&config1);
ButtonConfig config2;
AceButton button2(&config2);

void button1Handler(AceButton *button, uint8_t eventType, uint8_t buttonState);
void button2Handler(AceButton *button, uint8_t eventType, uint8_t buttonState);

// ---------------- WiFi / MQTT ----------------
const char *WIFI_SSID = "NetBastidas";
const char *WIFI_PASS = "0943489666";

// IP de la PC donde correrá Mosquitto
const char *MQTT_BROKER_IP = "192.168.100.19";
const int MQTT_PORT = 1883;

// ID del dispositivo MQTT (debe ser único)
const char *MQTT_CLIENT_ID = "ESP32_CULTIVO_MAIN";

// Topics
const char *TOPIC_SENSORES = "cultivo/sensores";
const char *TOPIC_ESTADO_BOMBA = "cultivo/estado/bomba";
const char *TOPIC_ESTADO_MODO = "cultivo/estado/modo";

const char *TOPIC_CMD_BOMBA = "cultivo/control/bomba";
const char *TOPIC_CMD_MODO = "cultivo/control/modo";

// ---------------- MQTT Cliente ----------------
WiFiClient espClient;
PubSubClient client(espClient);

// ---------------- Sensor de humedad suelo ----------------
int wetSoilVal = 1050; // valor cuando está mojado
int drySoilVal = 3050; // valor cuando está seco

// Rango ideal humedad (%)
int moistPerLow = 20;
int moistPerHigh = 80;

int sensorVal = 0;
int moisturePercentage = 0;

bool toggleRelay = LOW; // estado bomba
bool prevMode = true;   // true=Auto, false=Manual

float temperature1 = 0;
float humidity1 = 0;

// Timers
unsigned long previousMillis = 0;
const long interval = 2000;

unsigned long previousBuzzerMillis = 0;
const long buzzerInterval = 3000;

// ---------------- Utilidades ----------------
void controlBuzzer(int duration)
{
  digitalWrite(BuzzerPin, HIGH);
  delay(duration);
  digitalWrite(BuzzerPin, LOW);
}

void getMoisture()
{
  sensorVal = analogRead(SensorPin);
  moisturePercentage = map(sensorVal, drySoilVal, wetSoilVal, 0, 100);
  moisturePercentage = constrain(moisturePercentage, 0, 100);
}

void getWeather()
{
  temperature1 = dht.readTemperature();
  humidity1 = dht.readHumidity();
  if (isnan(temperature1) || isnan(humidity1))
  {
    Serial.println("Failed to read from DHT sensor!");
    temperature1 = 0;
    humidity1 = 0;
  }
}

void updateOLED()
{
  display.clearDisplay();
  display.setTextSize(2);
  display.setCursor(30, 2);
  display.print(moisturePercentage);
  display.print(" %");

  display.setTextSize(1);
  display.setCursor(1, 25);
  display.print("T:");
  display.print((int)temperature1);
  display.print("C, ");

  display.print("H:");
  display.print((int)humidity1);
  display.print("%  ");

  display.print(prevMode ? "A:" : "M:");
  display.print(toggleRelay ? "1" : "0");

  display.display();
}

// ---------------- MQTT Publish ----------------
void publishSensors()
{
  StaticJsonDocument<128> doc;
  doc["temperatura"] = (int)temperature1;
  doc["humedad"] = (int)humidity1;
  doc["humedad_suelo"] = moisturePercentage;

  char buffer[128];
  size_t n = serializeJson(doc, buffer);
  client.publish(TOPIC_SENSORES, buffer, n);
}

void publishPumpState()
{
  client.publish(TOPIC_ESTADO_BOMBA, toggleRelay ? "ON" : "OFF", true);
}

void publishMode()
{
  client.publish(TOPIC_ESTADO_MODO, prevMode ? "AUTO" : "MANUAL", true);
}

// ---------------- Control Bomba ----------------
void controlPumpAuto()
{
  if (!prevMode)
    return; // si está manual, no auto-control

  if (moisturePercentage < moistPerLow)
  {
    digitalWrite(RelayPin, HIGH);
    toggleRelay = HIGH;
  }
  if (moisturePercentage > moistPerHigh)
  {
    digitalWrite(RelayPin, LOW);
    toggleRelay = LOW;
  }
}

// ---------------- Buzzer Manual (alerta) ----------------
void handleBuzzer()
{
  if (prevMode)
    return; // solo en manual

  // alerta si está muy seco y bomba apagada
  if ((moisturePercentage < moistPerLow) && !(digitalRead(RelayPin)))
  {
    unsigned long currentMillis = millis();
    if (currentMillis - previousBuzzerMillis >= buzzerInterval)
    {
      previousBuzzerMillis = currentMillis;
      digitalWrite(BuzzerPin, !digitalRead(BuzzerPin));
    }
  }

  // alerta si está muy húmedo y bomba encendida
  if ((moisturePercentage > moistPerHigh) && digitalRead(RelayPin))
  {
    unsigned long currentMillis = millis();
    if (currentMillis - previousBuzzerMillis >= buzzerInterval)
    {
      previousBuzzerMillis = currentMillis;
      digitalWrite(BuzzerPin, !digitalRead(BuzzerPin));
    }
  }
}

// ---------------- Acciones locales ----------------
void togglePumpManual()
{
  if (prevMode)
    return; // solo en manual

  digitalWrite(RelayPin, !digitalRead(RelayPin));
  toggleRelay = !toggleRelay;

  publishPumpState();
  controlBuzzer(200);
}

void toggleMode()
{
  prevMode = !prevMode;
  digitalWrite(ModeLed, prevMode);

  // si se cambia a AUTO, se deja que auto-control ajuste en el siguiente loop, pero publicamos de inmediato el modo.
  publishMode();
  controlBuzzer(200);
}

// ---------------- WiFi ----------------
void setupWiFi()
{
  pinMode(wifiLed, OUTPUT);
  digitalWrite(wifiLed, LOW);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  Serial.print("Conectando a WiFi");
  while (WiFi.status() != WL_CONNECTED)
  {
    delay(400);
    Serial.print(".");
  }
  Serial.println("\nWiFi conectado!");
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());

  digitalWrite(wifiLed, HIGH);
}

// ---------------- MQTT Callback ----------------
// Acepta comandos:
// - Texto simple: "ON", "OFF", "AUTO", "MANUAL"
// - JSON: {"accion":"ON"} o {"modo":"AUTO"}
void mqttCallback(char *topic, byte *payload, unsigned int length)
{
  String msg;
  msg.reserve(length + 1);
  for (unsigned int i = 0; i < length; i++)
    msg += (char)payload[i];
  msg.trim();

  Serial.print("MQTT [");
  Serial.print(topic);
  Serial.print("] ");
  Serial.println(msg);

  // Intentar parsear JSON si parece JSON
  String cmd = msg;
  String modeCmd = msg;

  if (msg.startsWith("{"))
  {
    StaticJsonDocument<128> doc;
    DeserializationError err = deserializeJson(doc, msg);
    if (!err)
    {
      if (doc.containsKey("accion"))
        cmd = (const char *)doc["accion"];
      if (doc.containsKey("modo"))
        modeCmd = (const char *)doc["modo"];
    }
  }

  // --- Comando bomba ---
  if (String(topic) == TOPIC_CMD_BOMBA)
  {
    if (!prevMode)
    {
      cmd.toUpperCase();

      if (cmd == "ON")
      {
        digitalWrite(RelayPin, HIGH);
        toggleRelay = HIGH;
        publishPumpState();
        controlBuzzer(150);
      }
      else if (cmd == "OFF")
      {
        digitalWrite(RelayPin, LOW);
        toggleRelay = LOW;
        publishPumpState();
        controlBuzzer(150);
      }
      else if (cmd == "TOGGLE")
      {
        togglePumpManual();
      }
      Serial.print(">>> BOMBA ACTUAL: ");
      Serial.println(toggleRelay ? "ON" : "OFF");
    }
    return;
  }

  // --- Comando modo ---
  if (String(topic) == TOPIC_CMD_MODO)
  {
    modeCmd.toUpperCase();

    if (modeCmd == "AUTO")
    {
      prevMode = true;
      digitalWrite(ModeLed, prevMode);
      publishMode();
      controlBuzzer(150);
    }
    else if (modeCmd == "MANUAL")
    {
      prevMode = false;
      digitalWrite(ModeLed, prevMode);
      publishMode();
      controlBuzzer(150);
    }
    else if (modeCmd == "TOGGLE")
    {
      toggleMode();
    }
    Serial.print(">>> MODO ACTUAL: ");
    Serial.println(prevMode ? "AUTO" : "MANUAL");

    return;
  }
}

// ---------------- MQTT Reconnect ----------------
void reconnectMQTT()
{
  while (!client.connected())
  {
    Serial.print("Conectando a MQTT...");
    if (client.connect(MQTT_CLIENT_ID))
    {
      Serial.println("conectado!");

      client.subscribe(TOPIC_CMD_BOMBA);
      client.subscribe(TOPIC_CMD_MODO);

      // Publica estados al reconectar (retenidos)
      publishMode();
      publishPumpState();
    }
    else
    {
      Serial.print("falló, rc=");
      Serial.print(client.state());
      Serial.println(" reintentando en 2s...");
      delay(2000);
    }
  }
}

// ---------------- Setup / Loop ----------------
void setup()
{
  Serial.begin(115200);

  // Pines
  pinMode(SensorPin, INPUT);
  pinMode(RelayPin, OUTPUT);
  pinMode(BuzzerPin, OUTPUT);
  pinMode(ModeLed, OUTPUT);
  pinMode(RelayButtonPin, INPUT_PULLUP);
  pinMode(ModeSwitchPin, INPUT_PULLUP);

  digitalWrite(RelayPin, LOW);
  digitalWrite(BuzzerPin, LOW);
  digitalWrite(ModeLed, prevMode);

  // Botones
  config1.setEventHandler(button1Handler);
  config2.setEventHandler(button2Handler);
  button1.init(RelayButtonPin);
  button2.init(ModeSwitchPin);

  // DHT
  dht.begin();

  // OLED
  Wire.begin(21, 22);
  delay(200);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C))
  {
    Serial.println(F("SSD1306 allocation failed"));
    for (;;)
      ;
  }
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);

  // WiFi + MQTT
  setupWiFi();
  client.setServer(MQTT_BROKER_IP, MQTT_PORT);
  client.setCallback(mqttCallback);
  client.setBufferSize(256);

  // Inicio
  controlBuzzer(400);
  getMoisture();
  getWeather();
  updateOLED();
}

void loop()
{
  // Mantener WiFi
  if (WiFi.status() != WL_CONNECTED)
  {
    digitalWrite(wifiLed, LOW);
    setupWiFi();
  }

  // Mantener MQTT
  if (!client.connected())
    reconnectMQTT();
  client.loop();

  // Lectura periódica
  unsigned long currentMillis = millis();
  if (currentMillis - previousMillis >= interval)
  {
    previousMillis = currentMillis;

    getMoisture();
    getWeather();
    updateOLED();

    publishSensors();

    // si está en auto, puede cambiar bomba
    bool before = toggleRelay;
    controlPumpAuto();
    if (toggleRelay != before)
      publishPumpState();
  }

  // Buzzer (manual)
  handleBuzzer();

  // Botones
  button1.check();
  button2.check();
}

// ---------------- Handlers de botones ----------------
void button1Handler(AceButton *button, uint8_t eventType, uint8_t buttonState)
{
  switch (eventType)
  {
  case AceButton::kEventReleased:
    // Bomba solo en manual
    togglePumpManual();
    break;
  }
}

void button2Handler(AceButton *button, uint8_t eventType, uint8_t buttonState)
{
  switch (eventType)
  {
  case AceButton::kEventReleased:
    toggleMode();
    break;
  }
}