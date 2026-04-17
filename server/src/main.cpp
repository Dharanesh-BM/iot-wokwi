#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <LiquidCrystal_I2C.h>
#include <time.h>

// --- Hardware Initialization ---
LiquidCrystal_I2C lcd(0x27, 20, 4);

// --- Network Configuration ---
const char* ssid = "Wokwi-GUEST";
const char* password = "";
const char* mqtt_server = "broker.hivemq.com";
const char* ntpServer = "pool.ntp.org";
const long  gmtOffset_sec = 19800;
const int   daylightOffset_sec = 0;

// --- MQTT Topics ---
const char* topic_reqAccount = "Dharanesh/payment/reqAccount";
const char* topic_debitAmount = "Dharanesh/payment/debitAmount";
const char* topic_status = "Dharanesh/payment/statusOfDebit";
const char* topic_upiConfirmReq = "Dharanesh/payment/upi/confirmRequest";
const char* topic_upiConfirmRes = "Dharanesh/payment/upi/confirmResponse";

WiFiClient espClient;
PubSubClient client(espClient);

// --- Global JSON Database ---
DynamicJsonDocument db(2048); // Increased size for the larger schema

// Exact schema structure requested, using numeric IDs for the keypad
const char* initialDatabase = R"({
  "users": [
    {
      "userId": "U001",
      "name": "John Doe",
      "paymentMethods": {
        "Debit": {
          "id": "1234",
          "cvv": "123",
          "pin": "1111",
          "balance": 5000.00
        },
        "Credit": {
          "id": "9876",
          "cvv": "456",
          "pin": "2222",
          "creditLimit": 10000.00,
          "balance": 10000.00 
        },
        "UPI": {
          "id": "9999",
          "linkedBalance": 5000.00
        }
      }
    }
  ]
})";

String logs[4] = {"", "", "", ""};

bool upiPending = false;
String pendingUpiId = "";
String pendingUpiTxnId = "";
float pendingUpiAmount = 0.0;

String getTimeStr() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return "00:00";
  char timeStringBuff[10];
  strftime(timeStringBuff, sizeof(timeStringBuff), "%H:%M", &timeinfo);
  return String(timeStringBuff);
}

void addLog(String message) {
  logs[0] = logs[1]; logs[1] = logs[2]; logs[2] = logs[3];
  logs[3] = (getTimeStr() + " " + message).substring(0, 20); 
  for (int i = 0; i < 4; i++) {
    lcd.setCursor(0, i); lcd.print("                    "); 
    lcd.setCursor(0, i); lcd.print(logs[i]);
  }
}

void setup_wifi_and_time() {
  addLog("Connecting WiFi...");
  WiFi.begin(ssid, password, 6);
  while (WiFi.status() != WL_CONNECTED) delay(500);
  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
  struct tm timeinfo;
  while (!getLocalTime(&timeinfo)) delay(100); 
  addLog("WiFi & Time Sync OK");
}

bool findAccount(String reqType, String reqId, JsonObject& targetAccount, JsonObject& targetUser) {
  JsonArray users = db["users"];

  for (JsonObject user : users) {
    JsonObject method = user["paymentMethods"][reqType];
    const char* methodId = method["id"] | "";

    if (!method.isNull() && reqId == methodId) {
      targetAccount = method;
      targetUser = user;
      return true;
    }
  }

  return false;
}

void publishPaymentResult(const char* status, const char* message, String txnId = "", float newBalance = -1) {
  StaticJsonDocument<256> resDoc;
  resDoc["status"] = status;
  resDoc["message"] = message;

  if (txnId.length() > 0) {
    resDoc["txnId"] = txnId;
  }

  if (newBalance >= 0) {
    resDoc["newBalance"] = newBalance;
  }

  String output;
  serializeJson(resDoc, output);
  client.publish(topic_status, output.c_str());
}

void processUpiConfirmation(String answer) {
  answer.trim();
  answer.toLowerCase();

  if (!upiPending) {
    addLog("No UPI Pending");
    return;
  }

  if (answer != "y" && answer != "n") {
    addLog("UPI reply y/n");
    return;
  }

  JsonObject targetAccount;
  JsonObject targetUser;
  bool accountFound = findAccount("UPI", pendingUpiId, targetAccount, targetUser);

  if (answer == "n") {
    publishPaymentResult("FAILED", "UPI Rejected", pendingUpiTxnId);
    addLog("UPI Rejected");
  } else if (!accountFound) {
    publishPaymentResult("FAILED", "Account Error", pendingUpiTxnId);
    addLog("UPI Acct Err");
  } else {
    float currentBalance = targetAccount["linkedBalance"] | 0.0;

    if (currentBalance >= pendingUpiAmount) {
      float newBalance = currentBalance - pendingUpiAmount;
      targetAccount["linkedBalance"] = newBalance;
      targetUser["paymentMethods"]["Debit"]["balance"] = newBalance;

      publishPaymentResult("SUCCESS", "Payment Processed", pendingUpiTxnId, newBalance);
      addLog("UPI Paid Rs." + String((int)pendingUpiAmount));
    } else {
      publishPaymentResult("FAILED", "Insufficient Funds", pendingUpiTxnId);
      addLog("UPI No Funds");
    }
  }

  upiPending = false;
  pendingUpiId = "";
  pendingUpiTxnId = "";
  pendingUpiAmount = 0.0;
}

void callback(char* topic, byte* payload, unsigned int length) {
  String message;
  for (int i = 0; i < length; i++) message += (char)payload[i];

  if (String(topic) == topic_upiConfirmRes) {
    processUpiConfirmation(message);
    return;
  }

  StaticJsonDocument<256> reqDoc;
  if (deserializeJson(reqDoc, message)) return;

  String reqType = reqDoc["type"];
  String reqId = reqDoc["id"];
  String reqTxnId = reqDoc["txnId"] | "";
  
  // Search DB and grab the specific user object so we can sync balances later
  JsonObject targetAccount;
  JsonObject targetUser;
  bool accountFound = findAccount(reqType, reqId, targetAccount, targetUser);

  // --- Step 1: Verification Logic (Including PIN) ---
  if (String(topic) == topic_reqAccount) {
    StaticJsonDocument<128> resDoc;
    if (accountFound) {
      if (reqType == "Debit" || reqType == "Credit") {
        String reqPin = reqDoc["pin"];
        if (targetAccount["pin"] == reqPin) {
          resDoc["status"] = "VALID_ACCOUNT";
          addLog("Auth OK: " + reqId);
        } else {
          resDoc["status"] = "INVALID_PIN";
          addLog("Fail: Bad PIN");
        }
      } else {
        // UPI skips PIN in this flow
        resDoc["status"] = "VALID_ACCOUNT";
        addLog("Auth OK: " + reqId);
      }
    } else {
      resDoc["status"] = "ACCOUNT_NOT_FOUND";
      addLog("Fail: Bad ID");
    }
    String output;
    serializeJson(resDoc, output);
    client.publish(topic_status, output.c_str());
  }
  
  // --- Step 2: Debit & Linking Logic ---
  else if (String(topic) == topic_debitAmount) {
    float reqAmount = reqDoc["amount"];
    StaticJsonDocument<256> resDoc;
    
    if (!accountFound) {
      resDoc["status"] = "FAILED";
      resDoc["message"] = "Account Error";
      resDoc["txnId"] = reqTxnId;
      addLog("Txn Fail: Acct Err");
    } else {
      if (reqType == "UPI") {
        if (upiPending) {
          resDoc["status"] = "FAILED";
          resDoc["message"] = "UPI Device Busy";
          resDoc["txnId"] = reqTxnId;
          addLog("UPI Busy");
        } else {
          upiPending = true;
          pendingUpiId = reqId;
          pendingUpiTxnId = reqTxnId;
          pendingUpiAmount = reqAmount;

          StaticJsonDocument<192> confirmDoc;
          confirmDoc["id"] = reqId;
          confirmDoc["amount"] = reqAmount;
          confirmDoc["txnId"] = reqTxnId;
          confirmDoc["message"] = "Reply y or n";

          String confirmOutput;
          serializeJson(confirmDoc, confirmOutput);
          client.publish(topic_upiConfirmReq, confirmOutput.c_str());

          resDoc["status"] = "PENDING";
          resDoc["message"] = "Waiting for UPI";
          resDoc["txnId"] = reqTxnId;
          addLog("UPI Wait Rs." + String((int)reqAmount));
        }

        String output;
        serializeJson(resDoc, output);
        client.publish(topic_status, output.c_str());
        return;
      }

      if (reqType == "Credit") {
        float normalBalance = targetAccount["balance"] | 0.0;
        float creditLimit = targetAccount["creditLimit"] | 0.0;
        float amountFromLimit = 0.0;
        float creditFee = 0.0;

        if (normalBalance < reqAmount) {
          amountFromLimit = reqAmount - normalBalance;
          creditFee = amountFromLimit * 0.02;
        }

        float totalLimitDeduction = amountFromLimit + creditFee;

        if (creditLimit >= totalLimitDeduction) {
          float newNormalBalance = normalBalance >= reqAmount ? normalBalance - reqAmount : 0.0;
          float newCreditLimit = creditLimit - totalLimitDeduction;

          targetAccount["balance"] = newNormalBalance;
          targetAccount["creditLimit"] = newCreditLimit;

          resDoc["status"] = "SUCCESS";
          resDoc["message"] = amountFromLimit > 0 ? "Paid + 2% Fee" : "Payment Processed";
          resDoc["txnId"] = reqTxnId;
          resDoc["newBalance"] = newNormalBalance;
          resDoc["creditLimit"] = newCreditLimit;
          resDoc["fee"] = creditFee;
          addLog("Cred Paid Rs." + String((int)reqAmount));
        } else {
          resDoc["status"] = "FAILED";
          resDoc["message"] = "Credit Limit Low";
          resDoc["txnId"] = reqTxnId;
          addLog("Fail: Cr Limit");
        }
      } else {
        float currentBalance = targetAccount["balance"] | 0.0;

        if (currentBalance >= reqAmount) {
          float newBalance = currentBalance - reqAmount;
          targetAccount["balance"] = newBalance;
          targetUser["paymentMethods"]["UPI"]["linkedBalance"] = newBalance;
          
          resDoc["status"] = "SUCCESS";
          resDoc["message"] = "Payment Processed";
          resDoc["txnId"] = reqTxnId;
          resDoc["newBalance"] = newBalance;
          addLog("Paid Rs." + String((int)reqAmount)); 
        } else {
          resDoc["status"] = "FAILED";
          resDoc["message"] = "Insufficient Funds";
          resDoc["txnId"] = reqTxnId;
          addLog("Fail: No Funds");
        }
      }
    }
    String output;
    serializeJson(resDoc, output);
    client.publish(topic_status, output.c_str());
  }
}

void reconnect() {
  while (!client.connected()) {
    addLog("Connecting MQTT...");
    String clientId = "WokwiServer-" + String(WiFi.macAddress());
    if (client.connect(clientId.c_str())) {
      client.subscribe(topic_reqAccount);
      client.subscribe(topic_debitAmount);
      client.subscribe(topic_upiConfirmRes);
      addLog("System Ready.");
    } else { delay(5000); }
  }
}

void setup() {
  Serial.begin(115200);
  lcd.init(); lcd.backlight();
  
  DeserializationError err = deserializeJson(db, initialDatabase);
  if (err) Serial.println("DB Load Fail");
  
  setup_wifi_and_time();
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
}
