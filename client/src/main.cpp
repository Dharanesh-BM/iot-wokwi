#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <LiquidCrystal_I2C.h>
#include <Keypad.h>

// --- Hardware Initialization ---
LiquidCrystal_I2C lcd(0x27, 20, 4);

const byte ROWS = 4;
const byte COLS = 4;
char keys[ROWS][COLS] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};
byte rowPins[ROWS] = {19, 18, 5, 17}; 
byte colPins[COLS] = {16, 4, 2, 15}; 
Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

// --- Network Configuration ---
const char* ssid = "Wokwi-GUEST";
const char* password = "";
const char* mqtt_server = "broker.hivemq.com";

// --- MQTT Topics ---
const char* topic_reqAccount = "Dharanesh/payment/reqAccount";
const char* topic_debitAmount = "Dharanesh/payment/debitAmount";
const char* topic_status = "Dharanesh/payment/statusOfDebit";

WiFiClient espClient;
PubSubClient client(espClient);

// --- State Machine ---
enum State { MENU, WAIT_ACCOUNT_ID, WAIT_PIN, WAIT_SERVER_VERIFY, WAIT_AMOUNT, WAIT_SERVER_DEBIT, SHOW_RESULT };
State currentState = MENU;
String selectedType = "";
String currentId = "";
String currentPin = "";
String inputBuffer = ""; 
String currentTxnId = "";
unsigned long txnCounter = 0;

void updateInputLine();
void showMenu();
void sendVerifyRequest();

void setup_wifi() {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("Connecting WiFi...");
  WiFi.begin(ssid, password, 6);
  while (WiFi.status() != WL_CONNECTED) { delay(500); }
  lcd.setCursor(0, 1); lcd.print("WiFi Connected!");
  delay(1000);
}

void showMenu() {
  currentState = MENU;
  inputBuffer = "";
  currentPin = "";
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("=== PAYMENT MENU ===");
  lcd.setCursor(0, 1); lcd.print("1:Debit 2:Cred 3:UPI");
  lcd.setCursor(0, 2); lcd.print("Select Option:");
  updateInputLine();
}

void updateInputLine() {
  lcd.setCursor(0, 3);
  lcd.print("                    "); // Clear line
  lcd.setCursor(0, 3);
  
  if (currentState == WAIT_PIN) {
    String masked = ">";
    for(int i=0; i<inputBuffer.length(); i++) masked += "*";
    lcd.print(masked);
  } else {
    lcd.print(">" + inputBuffer);
  }
}

void sendVerifyRequest() {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("Verifying...");
  lcd.setCursor(0, 1); lcd.print("Please wait.");
  
  StaticJsonDocument<200> doc;
  doc["type"] = selectedType;
  doc["id"] = currentId;
  if (selectedType == "Debit" || selectedType == "Credit") {
    doc["pin"] = currentPin;
  }
  String output;
  serializeJson(doc, output);
  client.publish(topic_reqAccount, output.c_str());
  
  currentState = WAIT_SERVER_VERIFY;
}

void callback(char* topic, byte* payload, unsigned int length) {
  String message;
  for (int i = 0; i < length; i++) message += (char)payload[i];

  StaticJsonDocument<256> doc;
  if (deserializeJson(doc, message)) return;

  String status = doc["status"];
  
  if (currentState == WAIT_SERVER_VERIFY) {
    if (status == "VALID_ACCOUNT") {
      currentState = WAIT_AMOUNT;
      inputBuffer = "";
      lcd.clear();
      lcd.setCursor(0, 0); lcd.print("Account Verified!");
      lcd.setCursor(0, 1); lcd.print("Enter Amount (Rs):");
      updateInputLine();
    } else {
      lcd.clear();
      lcd.setCursor(0, 0); lcd.print("Auth Failed:");
      lcd.setCursor(0, 1); lcd.print(status);
      delay(3000);
      showMenu();
    }
  } 
  else if (currentState == WAIT_SERVER_DEBIT) {
    String responseTxnId = doc["txnId"] | "";
    if (currentTxnId.length() > 0 && responseTxnId != currentTxnId) {
      return;
    }

    String msg = doc["message"];

    if (status == "PENDING") {
      lcd.clear();
      lcd.setCursor(0, 0); lcd.print("UPI Approval...");
      lcd.setCursor(0, 1); lcd.print(msg.substring(0, 20));
      lcd.setCursor(0, 2); lcd.print("Check terminal");
      return;
    }

    currentState = SHOW_RESULT;
    lcd.clear();
    lcd.setCursor(0, 0); lcd.print(status == "SUCCESS" ? "TXN SUCCESSFUL" : "TXN FAILED");
    lcd.setCursor(0, 1); lcd.print(msg.substring(0, 20)); 
    
    if (status == "SUCCESS") {
      float newBal = doc["newBalance"];
      lcd.setCursor(0, 2); lcd.print("Bal: Rs."); lcd.print(newBal);

      if (selectedType == "Credit" && doc["creditLimit"].is<float>()) {
        float creditLimit = doc["creditLimit"];
        float fee = doc["fee"] | 0.0;
        lcd.setCursor(0, 3);
        lcd.print("CL:");
        lcd.print((int)creditLimit);
        lcd.print(" Fee:");
        lcd.print((int)fee);
        return;
      }
    }
    lcd.setCursor(0, 3); lcd.print("Press # for Menu");
  }
}

void reconnect() {
  while (!client.connected()) {
    lcd.clear(); lcd.setCursor(0, 0); lcd.print("Connecting MQTT...");
    String clientId = "WokwiClient-" + String(WiFi.macAddress());
    if (client.connect(clientId.c_str())) {
      client.subscribe(topic_status);
      lcd.setCursor(0, 1); lcd.print("Connected!");
      delay(1000);
      showMenu();
    } else { delay(5000); }
  }
}

void setup() {
  Serial.begin(115200);
  lcd.init(); lcd.backlight();
  setup_wifi();
  client.setServer(mqtt_server, 1883);
  client.setKeepAlive(60);
  client.setCallback(callback);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.disconnect(); WiFi.reconnect(); delay(1000); return;
  }
  if (!client.connected()) reconnect();
  client.loop();

  char key = keypad.getKey();

  if (key) {
    if (key == '*') { // Backspace
      if (inputBuffer.length() > 0) {
        inputBuffer.remove(inputBuffer.length() - 1);
        updateInputLine();
      }
    } 
    else if (key == '#') { // Enter
      if (currentState == SHOW_RESULT) { showMenu(); }
      else if (currentState == MENU) {
        if (inputBuffer == "1") { selectedType = "Debit"; }
        else if (inputBuffer == "2") { selectedType = "Credit"; }
        else if (inputBuffer == "3") { selectedType = "UPI"; }
        else { inputBuffer = ""; updateInputLine(); return; }
        
        currentState = WAIT_ACCOUNT_ID;
        inputBuffer = "";
        lcd.clear();
        lcd.setCursor(0, 0); lcd.print("Selected: " + selectedType);
        lcd.setCursor(0, 1); lcd.print("Enter Numeric ID:");
        updateInputLine();
      }
      else if (currentState == WAIT_ACCOUNT_ID) {
        if (inputBuffer.length() == 0) return;
        currentId = inputBuffer;
        inputBuffer = "";
        
        if (selectedType == "Debit" || selectedType == "Credit") {
          currentState = WAIT_PIN;
          lcd.clear();
          lcd.setCursor(0, 0); lcd.print("ID Accepted.");
          lcd.setCursor(0, 1); lcd.print("Enter 4-Digit PIN:");
          updateInputLine();
        } else {
          // UPI doesn't need PIN in this architecture
          sendVerifyRequest(); 
        }
      }
      else if (currentState == WAIT_PIN) {
        if (inputBuffer.length() == 0) return;
        currentPin = inputBuffer;
        inputBuffer = "";
        sendVerifyRequest();
      }
      else if (currentState == WAIT_AMOUNT) {
        if (inputBuffer.length() == 0) return;
        float amount = inputBuffer.toFloat();
        
        lcd.clear();
        lcd.setCursor(0, 0); lcd.print("Processing...");
        lcd.setCursor(0, 1); lcd.print("Rs. " + String(amount));
        
        StaticJsonDocument<200> doc;
        currentTxnId = "T" + String(millis()) + String(txnCounter++);
        doc["type"] = selectedType;
        doc["id"] = currentId;
        doc["amount"] = amount;
        doc["txnId"] = currentTxnId;
        String output;
        serializeJson(doc, output);
        client.publish(topic_debitAmount, output.c_str());
        
        currentState = WAIT_SERVER_DEBIT;
      }
    } 
    else {
      if (inputBuffer.length() < 19 && currentState != SHOW_RESULT && currentState != WAIT_SERVER_VERIFY && currentState != WAIT_SERVER_DEBIT) {
        inputBuffer += key;
        updateInputLine();
      }
    }
  }
}
