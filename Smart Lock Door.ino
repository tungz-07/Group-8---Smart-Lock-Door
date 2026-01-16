#define BLYNK_PRINT Serial
// Blynk Configuration
#define BLYNK_TEMPLATE_ID "TMPL65c-xu7WZ"
#define BLYNK_TEMPLATE_NAME "Smart Lock Door"
#define BLYNK_AUTH_TOKEN "dHVd63SC5Q60sL3rON9TrQ_HvbUv929Y"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <BlynkSimpleEsp32.h>
#include <Wire.h>
#include <SPI.h>
#include <MFRC522.h>
#include <Adafruit_Fingerprint.h>
#include <Keypad.h>
#include <LiquidCrystal_I2C.h>
#include <HTTPClient.h>
#include <Preferences.h>

// WiFi Credentials
char ssid[] = "Cong Phan";
char pass[] = "congphan";

// Google Apps Script URL for Logging 
String GAS_URL = "https://script.google.com/macros/s/AKfycbxmI6SYeBltHI-QIQOcU_4HaJhgRiy7_tbE2WE-CSkcOSFt1RdhrmsTSwVV6FB5Pg7k/exec";

#define RELAY_PIN 15    // Control Solenoid Lock
#define BUZZER_PIN 2    // Piezo Buzzer
#define BUTTON_PIN 32   // Physical Push Button (Inside)
#define SS_PIN 5        // RFID SDA/SS Pin
#define RST_PIN 4       // RFID Reset Pin

#define MAX_RFID 9      // Maximum number of RFID cards
#define MAX_FINGER 9    // Maximum number of Fingerprints

// OBJECTS 
MFRC522 rfid(SS_PIN, RST_PIN);          // RFID Instance
Adafruit_Fingerprint finger(&Serial2);  // Fingerprint Instance (RX-16, TX-17)
LiquidCrystal_I2C lcd(0x27, 20, 4);     // LCD 20x4 I2C
WidgetTerminal terminal(V2);            // Blynk Terminal Widget on Virtual Pin V2
Preferences pref;                       // Non-volatile storage (Flash memory)

// KEYPAD SETUP
char keys[4][4] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};
// Pin connections for Keypad rows and columns
byte rPins[4] = {13,12,14,27}; 
byte cPins[4] = {26,25,33,0};
Keypad keypad(makeKeymap(keys), rPins, cPins, 4, 4);

// VARIABLES
String currPass;              // Current System Password
String inputPass = "";        // Buffer for keypad input
bool isUnlocked = false;      // Door state flag
bool adminMode = false;       // Admin mode flag
int adminStep = 0;            // Admin menu state: 0: Menu, 1: AddRFID, 2: DelRFID, 3: AddFinger, 4: DelFinger
unsigned long unlockTimer = 0;// Timer for auto-locking
unsigned long lastLogTime = 0;// Timer to limit log frequency

// Function to trigger the buzzer
void beep(int d) {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(d);
  digitalWrite(BUZZER_PIN, LOW);
}

// Function to update LCD Display
void ui(String l1, String l2="", String l3="", String l4="") {
  // If Admin Mode is active -> Block standard UI updates
  // This prevents sensor loops from overwriting the Admin Menu
  if (adminMode) {
    lcd.clear();
    lcd.setCursor(5, 1);
    lcd.print("ADMIN MODE"); 
    return; // Exit immediately
  }
  // Normal Mode -> Show status info
  lcd.backlight(); 
  lcd.clear();
  lcd.setCursor(0,0); lcd.print(l1);
  lcd.setCursor(0,1); lcd.print(l2);
  lcd.setCursor(0,2); lcd.print(l3);
  lcd.setCursor(0,3); lcd.print(l4);
}

// URL Encoder for HTTP Requests
String urlEncode(String s) {
  s.replace(" ", "%20");
  return s;
}

// Function to send log data to Google Sheets
void logSheet(String method, String id) {
  if (WiFi.status() != WL_CONNECTED) return; // Check WiFi connection
  WiFiClientSecure c; 
  c.setInsecure(); // Ignore SSL certificate verification
  HTTPClient h;
  String url = GAS_URL + "?method=" + urlEncode(method) + "&id=" + urlEncode(id);
  h.begin(c, url);
  h.GET(); // Send GET request
  h.end();
}

// Main logic to unlock the door
void openDoor(String method, String id) {
  if (isUnlocked) return; // Prevent double triggering
  digitalWrite(RELAY_PIN, HIGH); // Activate Solenoid
  beep(150);
  isUnlocked = true;
  unlockTimer = millis(); // Record unlock time
  ui("    DOOR UNLOCKED", "Method: " + method, "ID: " + id, "Closing in 7s...");
  // Send logs if WiFi is connected (Rate limited to every 3s)
  if (WiFi.status() == WL_CONNECTED && millis() - lastLogTime > 3000) {
    Blynk.logEvent("door_opened", method + " " + id);
    logSheet(method, id);
    lastLogTime = millis();
  }
}

// ADMIN FUNCTIONS

// Display Admin Menu on Blynk Terminal
void showAdminMenu() {
  terminal.clear();
  terminal.println("=== ADMIN MENU ===");
  terminal.println("1. Add RFID");
  terminal.println("2. Delete RFID");
  terminal.println("3. Add Fingerprint");
  terminal.println("4. Delete Fingerprint");
  terminal.println("Type 1, 2, 3, 4 to select.");
  terminal.flush();
  adminStep = 0; // Reset state to Menu
  ui("ADMIN MODE", "Select on App:", "1.AddR 2.DelR", "3.AddF 4.DelF");
}

// Helper to find the first empty memory slot
int findFreeSlot(String type, int max) {
  for (int i = 1; i <= max; i++) {
    String key = type + String(i);
    if (type == "R") {
        // For RFID, check if the preference key is empty
        if (pref.getString(key.c_str(), "") == "") return i;
    } else {
        // For Fingerprint, return the index (validity checked by sensor later)
        return i; 
    }
  }
  return -1; // Memory full
}

// Function to Add new RFID Card (with Timeout)
void handleAddRFID() {
  int slot = findFreeSlot("R", MAX_RFID);
  if (slot == -1) {
    terminal.println("Error: RFID Memory Full!");
    ui("Admin Error", "RFID Full");
    adminStep = 0;
    return;
  }
  terminal.println("Scan new card now...");
  terminal.flush();
  ui("ADMIN MODE", "Scan Card Now...", "Waiting 10s...", "");
  unsigned long startWait = millis();
  while (millis() - startWait < 10000) { // 10-second timeout
    Blynk.run(); // Keep Blynk connection alive
    if (!adminMode) return; // Exit if Admin Mode is toggled off manually
    // Check for new card
    if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
       String uid = "";
       for (byte i = 0; i < rfid.uid.size; i++) {
         uid += (rfid.uid.uidByte[i] < 0x10 ? "0" : "") + String(rfid.uid.uidByte[i], HEX);
       }
       uid.toUpperCase();
       rfid.PICC_HaltA();
       // Check if card already exists
       for(int i=1; i<=MAX_RFID; i++) {
         if(pref.getString(("R"+String(i)).c_str(), "") == uid) {
            terminal.println("Error: Card exists at R" + String(i));
            ui("Error", "Card Exists!");
            delay(1000);
            showAdminMenu();
            return;
         }
       }
       // Save to Preferences (Flash Memory)
       pref.putString(("R" + String(slot)).c_str(), uid);
       terminal.println("Success! Added: R" + String(slot));
       ui("Success", "Added ID: R" + String(slot));
       beep(200);
       delay(1000);
       showAdminMenu();
       return;
    }
    delay(50);
  }
  terminal.println("Timeout: No card detected.");
  showAdminMenu();
}

// Function to Add Fingerprint (Non-blocking loop checks)
void handleAddFinger() {
  terminal.println("Checking free ID...");
  int id = 1;
  // Find free ID directly on the sensor
  while (id <= MAX_FINGER) {
    if (finger.loadModel(id) != FINGERPRINT_OK) break; // Load fail means ID is free
    id++;
  }
  if (id > MAX_FINGER) {
    terminal.println("Error: Fingerprint Full!");
    ui("Admin Error", "Finger Full");
    adminStep = 0;
    return;
  }
  terminal.println("Enrolling ID: F" + String(id));
  terminal.println("Step 1: Place finger");
  terminal.flush();
  ui("Enroll ID: F" + String(id), "Place Finger...", "", "");
  // --- Step 1: Capture Image ---
  unsigned long s = millis();
  int p = -1;
  while (p != FINGERPRINT_OK) {
    if (millis() - s > 10000) { terminal.println("Timeout!"); showAdminMenu(); return; }
    if (!adminMode) return; // Exit if Admin Mode cancelled
    Blynk.run();
    p = finger.getImage();
  }
  p = finger.image2Tz(1); // Convert to Template 1
  if (p != FINGERPRINT_OK) { terminal.println("Error: Bad Image"); showAdminMenu(); return; }
  terminal.println("Remove finger");
  ui("Enroll ID: F" + String(id), "Remove Finger", "Wait...", "");
  beep(100);
  delay(2000);
  // Wait for finger removal
  p = 0;
  while (p != FINGERPRINT_NOFINGER) {
    p = finger.getImage();
    Blynk.run();
  }
  // --- Step 2: Verification ---
  terminal.println("Step 2: Place same finger again");
  ui("Enroll ID: F" + String(id), "Place Again...", "", "");
  s = millis();
  p = -1;
  while (p != FINGERPRINT_OK) {
     if (millis() - s > 10000) { terminal.println("Timeout!"); showAdminMenu(); return; }
     if (!adminMode) return;
     Blynk.run();
     p = finger.getImage();
  }
  p = finger.image2Tz(2); // Convert to Template 2
  if (p != FINGERPRINT_OK) { terminal.println("Error: Bad Image"); showAdminMenu(); return; }
  // Create Model from both templates
  p = finger.createModel();
  if (p != FINGERPRINT_OK) { terminal.println("Error: No Match"); ui("Error", "No Match"); showAdminMenu(); return; }
  // Store Model to Sensor ID
  p = finger.storeModel(id);
  if (p == FINGERPRINT_OK) {
    terminal.println("Success! Added: F" + String(id));
    ui("Success", "Added ID: F" + String(id));
    beep(200); beep(200);
  } else {
    terminal.println("Error: Store Failed");
  }
  delay(1000);
  showAdminMenu();
}

// SETUP 
void setup() {
  Serial.begin(9600);
  Serial2.begin(57600, SERIAL_8N1, 16, 17); // Initialize AS608 Serial
  // Pin Modes
  pinMode(RELAY_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  digitalWrite(RELAY_PIN, LOW); // Lock by default
  Wire.begin(21, 22); // I2C for LCD (SDA=21, SCL=22)
  // LCD Init
  lcd.init();
  lcd.backlight();
  ui("System Booting...");
  // Load Preferences (saved password)
  pref.begin("smartlock", false);
  currPass = pref.getString("pass", "0000"); // Default pass 0000
  // Init Sensors
  SPI.begin();
  rfid.PCD_Init();
  finger.begin(57600);
  // WiFi Non-blocking Connection
  WiFi.begin(ssid, pass);
  int attempt = 0;
  while (WiFi.status() != WL_CONNECTED && attempt < 20) { // Try for 10 seconds
    delay(500);
    lcd.setCursor(0,1); lcd.print("Connecting WiFi...");
    attempt++;
  }
  // Blynk Init
  if (WiFi.status() == WL_CONNECTED) {
     Blynk.config(BLYNK_AUTH_TOKEN);
     ui("WiFi Connected", "Blynk Ready");
  } else {
     ui("WiFi Failed", "Offline Mode");
  }
  delay(1500);
  ui("  SMART LOCK", "   Ready...", "Pass/Card/Finger", "");
}

// MAIN LOOPS 

// Process Keypad Input
void checkKeypad() {
  char k = keypad.getKey();
  if (!k) return;
  beep(50);
  if (k == '#') { // Enter Key
    if (inputPass == currPass) {
      openDoor("Password", "P0");
    } else {
      ui("    WRONG PASS", "Try Again");
      beep(300);
      delay(1000);
      ui("  SMART LOCK", "   Ready...", "Pass/Card/Finger", "");
    }
    inputPass = ""; // Clear buffer
  } 
  else if (k == '*') { // Clear Key
    inputPass = "";
    ui("  SMART LOCK", "   Cleared", "Pass/Card/Finger", "");
  } 
  else { // Number Input
    inputPass += k;
    // Mask Password on Screen
    lcd.setCursor(0,3);
    String mask = "";
    for(int i=0; i<inputPass.length(); i++) mask += "*";
    lcd.print("Input: " + mask);
  }
}

// Process RFID Input
void checkRFID() {
  if (adminMode) return; // Disable sensor if in Admin Mode
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) return;
  // Read UID
  String uid = "";
  for (byte i = 0; i < rfid.uid.size; i++) {
    uid += (rfid.uid.uidByte[i] < 0x10 ? "0" : "") + String(rfid.uid.uidByte[i], HEX);
  }
  uid.toUpperCase();
  rfid.PICC_HaltA();
  // Check against stored IDs
  for (int i = 1; i <= MAX_RFID; i++) {
    String key = "R" + String(i);
    if (pref.getString(key.c_str(), "") == uid) {
      openDoor("RFID", key);
      return;
    }
  }
  // Unknown Card
  ui("  ACCESS DENIED", "Unknown Card");
  beep(500);
  delay(1000);
  ui("  SMART LOCK", "   Ready...", "Pass/Card/Finger", "");
}

// Process Fingerprint Input
void checkFingerLoop() {
  if (adminMode) return;
  if (finger.getImage() != FINGERPRINT_OK) return;
  if (finger.image2Tz() != FINGERPRINT_OK) return;
  // Search Database
  int p = finger.fingerFastSearch();
  if (p == FINGERPRINT_OK) {
    openDoor("Fingerprint", "F" + String(finger.fingerID));
  } 
  else {
    ui("  ACCESS DENIED", "Unknown Finger");
    beep(500);
    delay(1000);
    ui("  SMART LOCK", "   Ready...", "Pass/Card/Finger", "");
  }
}

// System Main Loop
void loop() {
  if (WiFi.status() == WL_CONNECTED) Blynk.run();
  // Physical Button Logic (Inside)
  if (digitalRead(BUTTON_PIN) == LOW) {
    delay(50); // Debounce
    if (digitalRead(BUTTON_PIN) == LOW) {
       openDoor("Button", "B0");
       while(digitalRead(BUTTON_PIN) == LOW); // Wait for release
    }
  }
  // Auto-Lock Logic (7 Seconds)
  if (isUnlocked && millis() - unlockTimer > 7000) {
    digitalWrite(RELAY_PIN, LOW); // Deactivate Solenoid
    isUnlocked = false;
    ui("   DOOR LOCKED", "System Ready");
    delay(1000);
    ui("  SMART LOCK", "   Ready...", "Pass/Card/Finger", "");
  }
  // Only run sensors if NOT in Admin Mode
  if (!adminMode) {
    checkKeypad();
    checkRFID();
    checkFingerLoop();
  }
}

// BLYNK HANDLERS 

// Admin Mode Toggle Switch (V4)
BLYNK_WRITE(V4) {
  int val = param.asInt();
  if (val == 1) {
    adminMode = true;
    showAdminMenu();
  } 
  else {
    adminMode = false;
    terminal.println("--- ADMIN EXIT ---");
    terminal.flush();
    ui("  SMART LOCK", "   Ready...", "Pass/Card/Finger", "");
    // Reset state variables
    adminStep = 0;
  }
}

// App Unlock Button (V1)
BLYNK_WRITE(V1) {
  if (param.asInt() && !adminMode) openDoor("Blynk App", "User");
}

// Change Password Widget (V3) - Only allowed in Admin Mode
BLYNK_WRITE(V3) {
  if (!adminMode) {
    terminal.println("ERROR: Turn on Admin Mode to change password.");
    terminal.flush();
    return;
  }
  String newP = param.asStr();
  if (newP.length() == 4) {
    currPass = newP;
    pref.putString("pass", currPass); // Save to Flash
    terminal.println("SUCCESS: Password changed to " + currPass);
    ui("Pass Changed", "New: " + currPass);
    beep(200); 
  } 
  else {
    terminal.println("ERROR: Pass must be 4 digits");
  }
  terminal.flush();
}

// Terminal Input Handler (V2) - Process Menu & Commands
BLYNK_WRITE(V2) {
  if (!adminMode) {
    terminal.println("Please Turn ON Admin Mode first.");
    terminal.flush();
    return;
  }
  String input = param.asStr();
  input.trim(); // Remove whitespace
  // MENU SELECTION
  if (adminStep == 0) {
    if (input == "1") {
      adminStep = 1; // State: Adding RFID
      handleAddRFID();
    }
    else if (input == "2") {
      adminStep = 2; // State: Deleting RFID
      terminal.println("Enter ID to delete (e.g., delr1):");
      terminal.flush();
    }
    else if (input == "3") {
      adminStep = 3; // State: Adding Finger
      handleAddFinger();
    }
    else if (input == "4") {
      adminStep = 4; // State: Deleting Finger
      terminal.println("Enter ID to delete (e.g., delf1):");
      terminal.flush();
    }
    else {
      terminal.println("Invalid Option. Type 1-4.");
      terminal.flush();
    }
  } 
  // DELETE RFID PROCESS
  else if (adminStep == 2) {
    input.toLowerCase();
    if (input.startsWith("delr")) {
       String idStr = input.substring(4); // Extract number after 'delr'
       int id = idStr.toInt();
       if (id >= 1 && id <= MAX_RFID) {
         pref.remove(("R"+String(id)).c_str()); // Remove from Flash
         terminal.println("Deleted RFID: R" + String(id));
         ui("Deleted", "R" + String(id));
       } else {
         terminal.println("Invalid ID");
       }
       delay(1000);
       showAdminMenu();
    } else {
      terminal.println("Wrong format. Type 'delr1'. Or type 'cancel'");
      if (input == "cancel") showAdminMenu();
    }
  }

  // DELETE FINGER PROCESS
  else if (adminStep == 4) {
    input.toLowerCase();
    if (input.startsWith("delf")) {
       String idStr = input.substring(4);
       int id = idStr.toInt();
       if (id >= 1 && id <= MAX_FINGER) {
         // Delete from Sensor Database
         if (finger.deleteModel(id) == FINGERPRINT_OK) {
           terminal.println("Deleted Finger: F" + String(id));
           ui("Deleted", "F" + String(id));
         } else {
           terminal.println("Delete Failed or Empty");
         }
       } else {
         terminal.println("Invalid ID");
       }
       delay(1000);
       showAdminMenu();
    } else {
      terminal.println("Wrong format. Type 'delf1'. Or type 'cancel'");
       if (input == "cancel") showAdminMenu();
    }
  }
  
  terminal.flush();
}