//Author: Moragor
//Version: 1.0.1
//Created: 05-May-2020
//Last edited: 06-Mar-2021
//License: MIT license (X11, see bottom)


#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <EEPROM.h>
#include <Adafruit_INA219.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_MCP4725.h>

#define SCREEN_WIDTH 128        // OLED display width, in pixels
#define SCREEN_HEIGHT 64        // OLED display height, in pixels
#define buttonPinUp 12
#define buttonPinDn 11
#define buttonPinOk 10
#define logInterval  1000       //The time between measurements
#define sdInterval 1000         //The time between datapoints collected for the SD card. Use multiples of logInterval
#define SD_CS 48
#define DAC_MAX 4095            //The MCP4725 is a 12 bit DAC, higher values would wrap around to 0
#define maxOver 30              //The load is stopped if the current is this many mA too high
#define maxDrift 50             //It's also stopped if the DAC has moved this many steps since the start of the test, because then the load isn't following it
#define cutoffDefault 3000      //LiIon cutoff voltage in mV, adjustable before the test
#define cutoffMin 2600          //Lowest selectable LiIon cutoff in mV
#define cutoffMax 3500          //Highest selectable LiIon cutoff in mV
#define cutoffStep 50           //Change per button press in mV
#define calDefault 0.988        //Current calibration, used until one is saved from the menu
#define calMin 0.8              //Lowest calibration
#define calMax 1.2              //Highest calibration
#define calStep 0.001           //Change per button press
#define calCurrent 500          //Current during the calibration in mA
float current_mA = 0;
float power_mW = 0;
float loadvoltage = 0;
float capacity_mAh = 0;
float capacity_mWh = 0;
unsigned long prevMillis = 0;
unsigned long startMillis;
byte sPassed = 0;
byte minPassed = 0;
byte hPassed = 0;
float endVoltage;
byte mode = 1;
int amp = 300;
unsigned long sdTime = 0;
bool sdMissing = 0;
bool sdError = 0;               //A card is present, but the logfile could not be created or written
float currentCal;               //True current = INA219 reading x currentCal

Adafruit_MCP4725 dac;
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire);
Adafruit_INA219 ina219;
File logfile;

void setup()
{
  Serial.begin(9600);
  delay(1000);
  Serial.println("Starting ...");
  Serial.println(F("Build: " __DATE__ " " __TIME__));     //Shows which build is on the board
  pinMode(buttonPinUp, INPUT_PULLUP);
  pinMode(buttonPinDn, INPUT_PULLUP);
  pinMode(buttonPinOk, INPUT_PULLUP);
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  dac.begin(0x60);
  dac.setVoltage(0, true);
  if (!SD.begin(SD_CS)) {
    sdMissing = 1;            //Checking if a SD card is present
  }
  Serial.println(sdMissing ? F("SD: no card") : F("SD: card OK"));
  ina219.begin();     // Initialize the INA219. By default the initialization will use the largest range (32V, 2A).
  // To use a slightly lower 32V, 1A range (higher precision on amps):
  ina219.setCalibration_32V_1A();
  // Or to use a lower 16V, 400mA range (higher precision on volts and amps):
  //ina219.setCalibration_16V_400mA();
  loadCalibration();
  testMode();     //Starting the mode selection subroutine (I always wanted to use that word :D)
  if (mode == 3) {
    testCutoff();   //Starting the cutoff voltage selection (LiIon only)
  }
  testAmp();      //Starting the test current selection
  testBattery();  //Starting the battery test
}

void loop()
{
  //nuffing
}

float readCurrent()      //Reads the INA219 current and corrects it with currentCal
{
  return ina219.getCurrent_mA() * currentCal;
}

void loadCalibration()      //Reads the calibration that was saved from the menu
{
  EEPROM.get(0, currentCal);
  if (!(currentCal >= calMin && currentCal <= calMax)) {      //Nothing has been saved yet
    currentCal = calDefault;
  }
  Serial.print(F("Calibration: "));
  Serial.println(currentCal, 3);
}

void testMode()
{
  bool buttonState1;
  bool lastButtonState1 = HIGH;
  unsigned long lastDebounceTime1 = 0;
  bool buttonState2;
  bool lastButtonState2 = HIGH;
  unsigned long lastDebounceTime2 = 0;
  while (1) {     //creates an infinite loop which is exited with "break"
    modeDisplay();      //See the modeDisplay function bellow
    if (digitalRead(buttonPinOk) == LOW) {
      while (digitalRead(buttonPinOk) == LOW) {     //No clue how to debounce while switching from one function to another, so I make it on button release
        delay(50);
      }
      if (mode == 1)
      {
        endVoltage = 0.8;     //Alkaline batteries
        break;
      }
      else if (mode == 2)
      {
        endVoltage = 1.0;     //NiMh batteries
        break;
      }
      else if (mode == 4)
      {
        calibrateCurrent();   //Comes back to this menu when it's done
      }
      else
      {
        endVoltage = cutoffDefault / 1000.0;     //LiPo batteries (one cell), adjusted in testCutoff
        break;
      }
    }


    bool reading1 = digitalRead(buttonPinUp);
    if (reading1 != lastButtonState1) {
      lastDebounceTime1 = millis();
    }
    if ((millis() - lastDebounceTime1) > 50) {
      if (reading1 != buttonState1) {
        buttonState1 = reading1;
        if (buttonState1 == LOW) {
          mode--;
          if (mode == 0)
          {
            mode = 4;
          }
        }
      }
    }
    lastButtonState1 = reading1;

    bool reading2 = digitalRead(buttonPinDn);
    if (reading2 != lastButtonState2) {
      lastDebounceTime2 = millis();
    }
    if ((millis() - lastDebounceTime2) > 50) {
      if (reading2 != buttonState2) {
        buttonState2 = reading2;
        if (buttonState2 == LOW) {
          mode++;
          if (mode >= 5)
          {
            mode = 1;
          }
        }
      }
    }
    lastButtonState2 = reading2;
  }
}

void calibrateCurrent()     //Holds a steady current, so the reading can be matched to a meter in line with the battery
{
  int dacv = 0;
  while (readCurrent() < calCurrent) {      //This ramps up the DAC voltage until the current is reached
    if (batteryLow() || dacv >= DAC_MAX) {
      calibrationFailed();
      return;
    }
    dacv++;
    dac.setVoltage(dacv, false);
  }

  while (digitalRead(buttonPinOk) == HIGH) {      //The DAC stays put here, so only the reading changes and not the real current
    if (batteryLow()) {
      calibrationFailed();
      return;
    }
    if (currentAbove(calCurrent * 1.5)) {     //Changing the calibration can't raise the reading this far
      loadFault();
    }
    calDisplay();
    if (digitalRead(buttonPinUp) == LOW) {
      currentCal = constrain(currentCal + calStep, calMin, calMax);
      delay(200);                                 //One step per press, holding the button keeps changing the value
    }
    if (digitalRead(buttonPinDn) == LOW) {
      currentCal = constrain(currentCal - calStep, calMin, calMax);
      delay(200);
    }
  }

  loadOff();
  EEPROM.put(0, currentCal);
  Serial.print(F("Calibration saved: "));
  Serial.println(currentCal, 3);
  calMessage(F("Saved"));
}

bool batteryLow()     //This is also true if no battery is connected
{
  loadvoltage = (ina219.getBusVoltage_V() + (ina219.getShuntVoltage_mV() / 1000));
  return loadvoltage < cutoffDefault / 1000.0;
}

void calibrationFailed()      //Turns off the load and goes back to the last saved calibration
{
  loadOff();
  loadCalibration();
  calMessage(F("Use a\ncharged\nLiIon"));
}

void testCutoff()      //In this function the LiIon cutoff voltage is set.
{
  int cutoff = cutoffDefault;     //In mV, whole numbers avoid rounding errors
  while (1) {
    cutoffDisplay(cutoff);
    if (digitalRead(buttonPinOk) == LOW) {
      while (digitalRead(buttonPinOk) == LOW) {     //Waiting for the release, otherwise testAmp would be skipped
        delay(50);
      }
      break;
    }
    if (digitalRead(buttonPinUp) == LOW) {
      cutoff = adjustCutoff(buttonPinUp, cutoffStep, cutoff);
    }
    if (digitalRead(buttonPinDn) == LOW) {
      cutoff = adjustCutoff(buttonPinDn, -cutoffStep, cutoff);
    }
  }
  endVoltage = cutoff / 1000.0;
  Serial.print(F("Cutoff voltage: "));
  Serial.println(endVoltage);
}

int adjustCutoff(byte pin, int change, int cutoff)     //One step per press, holding the button for 750ms+ keeps changing the value
{
  unsigned long tPressed = millis();
  bool hold = 0;
  delay(5);                                       //Debounce delay
  while (digitalRead(pin) == LOW) {
    if (millis() - tPressed >= 750) {
      hold = 1;
      cutoff = constrain(cutoff + change, cutoffMin, cutoffMax);
      cutoffDisplay(cutoff);
      delay(100);
    }
  }
  if (!hold) {
    cutoff = constrain(cutoff + change, cutoffMin, cutoffMax);
  }
  return cutoff;
}

void testAmp()      //In this function the test current is set.
{
  while (1) {     //creates an infinite loop which is exited with "break"
    ampDisplay();      //See the ampDisplay function bellow

    //Ok button
    if (digitalRead(buttonPinOk) == LOW) {      //No debounce needed here, the function ends when the button is pressed.
      break;
    }

    //Up button
    unsigned long tPressed1;
    bool hold1 = 0;
    bool lastButtonState1 = HIGH;
    if (digitalRead(buttonPinUp) == LOW) {
      lastButtonState1 = LOW;
      tPressed1 = millis();
      delay(5);                                      //Debounce delay
      while (digitalRead(buttonPinUp) == LOW) {       //While the button is held this loop repeats.
        while (digitalRead(buttonPinUp) == LOW && millis() - tPressed1 >= 750) {      //This loop goes active when the button is held for 750ms.
          hold1 = 1;      //Shows that the "auto" mode was used for later.
          amp += 5;       //While the button is held for 750ms+ the test current raises by 5mA every ~50ms.
          if (amp > 600)  //This if statement limits the max current to 600mA and keeps the power bellow what my MOSFET heatsink can handle when testing a 1S LiPo.
          {
            amp = 600;
          }
          ampDisplay();
          delay(50);
        }
      }
    }
    //When the button is released it gets checked if "auto" mode was used.
    //If not the test current is raised by 5mA.
    //If yes the "auto" indicator is reset and the current isn't raised an additional time.
    if (digitalRead(buttonPinUp) == HIGH && lastButtonState1 == LOW && hold1 == 0) {
      amp += 5;
      if (amp > 600)
      {
        amp = 600;
      }
      lastButtonState1 = HIGH;
    }
    else if (digitalRead(buttonPinUp) == HIGH && lastButtonState1 == LOW && hold1 == 1) {
      hold1 = 0;
      lastButtonState1 = HIGH;
    }

    //Down button, basically the same as the up button.
    unsigned long tPressed2;
    bool hold2 = 0;
    bool lastButtonState2 = HIGH;
    if (digitalRead(buttonPinDn) == LOW) {
      lastButtonState2 = LOW;
      tPressed2 = millis();
      delay(5);
      while (digitalRead(buttonPinDn) == LOW) {
        while (digitalRead(buttonPinDn) == LOW && millis() - tPressed2 >= 750) {
          hold2 = 1;
          amp -= 5;
          if (amp < 100)
          {
            amp = 100;
          }
          ampDisplay();
          delay(50);
        }
      }
    }
    if (digitalRead(buttonPinDn) == HIGH && lastButtonState2 == LOW && hold2 == 0) {
      amp -= 5;
      if (amp < 100)
      {
        amp = 100;
      }
      lastButtonState2 = HIGH;
    }
    else if (digitalRead(buttonPinDn) == HIGH && lastButtonState2 == LOW && hold2 == 1) {
      hold2 = 0;
      lastButtonState2 = HIGH;
    }
  } //main loop
} //function

void testBattery()    //This is the main test function.
{
  int cycleMillis = 0;
  int dacv = 0;
  if (amp < 360) {
    ina219.setCalibration_16V_400mA();      //Using the high precision mode when the test current is low.
  }

  loadvoltage = (ina219.getBusVoltage_V() + (ina219.getShuntVoltage_mV() / 1000));      //This tests if the battery is actually charged enough for the test.
  Serial.print("Start voltage: ");
  Serial.println(loadvoltage);

  if (endVoltage >= loadvoltage)
  {
    dac.setVoltage(0, false);
    display.clearDisplay();
    display.setTextSize(2);
    display.setTextColor(WHITE);
    display.setCursor(0, 0);
    display.println();
    display.println(F("  Battery"));
    display.print(F("    low!"));
    display.display();
    return;                     //This exits the testBattery function and starts the empty loop preventing tests on an empty battery.
  }
  else
  {
    sdMissing = !SD.begin(SD_CS);   //Checking the card again, in case it was inserted or swapped after power-up
    if (!sdMissing) {             //The "!" makes something negative. In this case it means "if SD is not missing" or "sdMissing == 0".
      logInit();                  //This function creates a new logfile on the SD card if it's present.
    }
    else {
      Serial.println(F("SD: no card, test will not be logged"));
    }
    for (readCurrent(); readCurrent() < (amp - 5); dacv++) {      //This ramps up the DAC voltage until the current through the MOSFET is slightly bellow the desired value.
      if (dacv > DAC_MAX) {       //The battery can't deliver the selected current
        rampFailed();
        return;
      }
      dac.setVoltage(dacv, false);
      Serial.println(dacv);
    }
    delay(25);
    for (readCurrent(); readCurrent() < amp; dacv++) {      //This slowly ramps up the DAC voltage until the desired current through the MOSFET is reached.
      if (dacv > DAC_MAX) {       //The battery can't deliver the selected current
        rampFailed();
        return;
      }
      dac.setVoltage(dacv, false);
      Serial.println(dacv);
      delay(25);
    }

    Serial.print("Final DAC v: ");
    Serial.println(dacv);
    int startDac = dacv;        //The DAC should stay close to this during the whole test
    
    startMillis = millis();     //This records the time the actual test starts.
    prevMillis = startMillis;   //prevMillis is the time the last measuremant was taken
    while (loadvoltage > endVoltage) {
      cycleMillis = millis() - prevMillis;     //cycleMillis is the time the last cycle took
      prevMillis = millis();
      current_mA = readCurrent();
      loadvoltage = (ina219.getBusVoltage_V() + (ina219.getShuntVoltage_mV() / 1000));
      Serial.println(loadvoltage);
      power_mW = current_mA * loadvoltage;
      capacity_mAh = capacity_mAh + (current_mA * cycleMillis / 3600000.0);     //The capacity is added up durring the test
      capacity_mWh = capacity_mWh + (current_mA * loadvoltage * cycleMillis / 3600000.0);     //3600000 is the number of milliseconds in a hour
      sPassed = ((prevMillis - startMillis) / 1000) % 60;     //For the % operation see https://www.arduino.cc/reference/en/language/structure/arithmetic-operators/remainder/
      minPassed = ((prevMillis - startMillis) / 60000) % 60;
      hPassed = ((prevMillis - startMillis) / 3600000);

      testDisplay();      //This function displays the collected data on the OLED screen
      if (!sdMissing && !sdError && (prevMillis - sdTime >= sdInterval - logInterval / 2 || sdTime == 0)) {     //This writes a datapoint to the SD card every "sdInterval" milliseconds if a card is present. sdTime == 0 is for the very first datapoint at 0 seconds.
        logLog();                                                                               //Initially I recorded a datapoint every cycle, but this lead to an unnecessarily high ammount of datapoints.
        sdTime = prevMillis;     //Counting from the start of the cycle (with half a cycle of tolerance above), so the time spent writing doesn't cause skipped datapoints
      }
      if (currentAbove(amp + maxOver) || abs(dacv - startDac) > maxDrift) {
        loadFault();
      }
      if (readCurrent() < (amp - 1) && dacv < DAC_MAX) {
        dacv++;
        dac.setVoltage(dacv, false);
      }
      if (readCurrent() > (amp + 1) && dacv > 0) {      //Below 0 the DAC would wrap around to its maximum
        dacv--;
        dac.setVoltage(dacv, false);
      }

      delay((logInterval - 1) - (millis() % logInterval));      //This little calculation makes sure a cycle always takes the same ammount of time
    }
  }
  if (!sdMissing && !sdError && sdTime != prevMillis) {     //As soon as the end voltage is reached and the while loop ends a last datapoint is recorded if a SD card is present and the loop has not already logged it
    logLog();
  }
  loadOff();                              //"Turn off" the MOSFET to prevent overdischarge
  logfile.close();                        //The logfile on the SD card is saved and closed
  display.setTextSize(1);                 //A text on the OLED indicates the end of the test. The display id not cleared, so the last measurment stays displayed.
  display.setCursor(0, 57);
  display.println(F("Test finished"));
  display.display();
}

bool currentAbove(int limit)      //Two readings in a row, so a single bad one doesn't stop the test
{
  return readCurrent() > limit && readCurrent() > limit;
}

void loadOff()     //Turns off the load and checks that it really is off
{
  dac.setVoltage(0, false);
  delay(100);
  if (currentAbove(maxOver)) {
    loadFault();
  }
}

void loadFault()     //Stops everything if the current runs away or the load doesn't follow the DAC anymore
{
  dac.setVoltage(0, false);               //Turn off the load first
  logfile.close();
  Serial.println(F("Stopped: the load is out of control"));
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println(F("Unplug the"));
  display.println(F("battery!"));
  display.setTextSize(1);
  display.setCursor(0, 40);
  display.println(F("The load is out of"));
  display.println(F("control"));
  display.display();
  while (1);                              //Only a reset leaves this screen, because the load could still be on
}

void rampFailed()     //Ends the test if the selected current can't be reached even with the MOSFET fully on
{
  loadOff();                              //Turn off the load first
  logfile.close();
  Serial.println(F("Test stopped: battery can't reach the selected current"));
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println(F("Current"));
  display.println(F("too high"));
  display.setTextSize(1);
  display.setCursor(0, 40);
  display.println(F("Battery can't reach"));
  display.print(amp);
  display.println(F("mA"));
  display.display();
}

void modeDisplay()        //This is the display for the test mode selection (battery type)
{
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println(F("SelectMode"));
  display.setTextSize(1);
  if (mode == 1) {
    display.setTextColor(BLACK, WHITE);     //(BLACK, WHITE) highlights the background of the text to show which mode is selected
  }
  else {
    display.setTextColor(WHITE);
  }
  display.println(F("Alkaline Bat. (1.5V) "));      //With F() the text isn't loaded into ram which is nice if you're short on ram
  if (mode == 2) {
    display.setTextColor(BLACK, WHITE);
  }
  else {
    display.setTextColor(WHITE);
  }
  display.println(F("NiMh Battery (1.2V)  "));
  if (mode == 3) {
    display.setTextColor(BLACK, WHITE);
  }
  else {
    display.setTextColor(WHITE);
  }
  display.println(F("LiIon Bat. (3.6-3.8V)"));
  if (mode == 4) {
    display.setTextColor(BLACK, WHITE);
  }
  else {
    display.setTextColor(WHITE);
  }
  display.println(F("Calibrate current    "));
  if (sdMissing) {
    display.setTextColor(WHITE);
    display.setCursor(0, 57);
    display.print(F("No SD card!"));
  }
  display.display();
}

void calDisplay()         //This is the display for the current calibration
{
  float current = 0;
  for (byte i = 0; i < 20; i++) {       //An average is steadier than a single reading
    current += readCurrent() / 20;
  }
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println(F("Calibrate"));
  display.setCursor(0, 20);
  display.print(current, 1);
  display.print(F("mA"));
  display.setTextSize(1);
  display.setCursor(0, 42);
  display.print(F("Up/Down: match meter"));
  display.setCursor(0, 57);
  display.print(F("Cal "));
  display.print(currentCal, 3);
  display.print(F("   OK: save"));
  display.display();
}

void calMessage(const __FlashStringHelper *text)      //Shows how the calibration ended
{
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.print(text);
  display.display();
  delay(2000);
}

void cutoffDisplay(int cutoff)        //This is the display for the LiIon cutoff voltage selection
{
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println(F("Cutoff V"));
  display.setCursor(0, 25);
  display.print(cutoff / 1000.0);
  display.print(F("V"));

  if (sdMissing) {
    display.setTextSize(1);
    display.setCursor(0, 57);
    display.print(F("No SD card!"));
  }
  display.display();
}

void ampDisplay()        //This is the display for the test current selection
{
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println(F("Select mA"));
  display.setCursor(0, 25);
  display.print(amp );
  display.print("mA");

  if (sdMissing) {
    display.setTextSize(1);
    display.setCursor(0, 57);
    display.print(F("No SD card!"));
  }
  display.display();
}

void testDisplay()                  //This function displays the collected data on the OLED during the actual test
{
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.print(F("Capacity "));
  display.print(capacity_mAh);
  display.println(F("mAh"));
  display.print(F("Energy "));
  display.setCursor(54, 8);
  display.print(capacity_mWh);
  display.println(F("mWh"));
  display.print(F("Voltage "));
  display.setCursor(54, 16);
  display.print(loadvoltage);
  display.println(F("V"));
  display.print(F("Current "));
  display.setCursor(54, 24);
  display.print(current_mA);
  display.println(F("mA"));
  display.print(F("Power "));
  display.setCursor(54, 32);
  display.print(power_mW);
  display.println(F("mW"));
  display.print(F("Time "));
  display.setCursor(54, 40);
  display.print(hPassed);
  display.print(F(":"));
  if (minPassed < 10) {             //This adds a leading zero if the value is bellow 10
    display.print(F("0"));
  }
  display.print(minPassed);
  display.print(F(":"));
  if (sPassed < 10) {
    display.print(F("0"));
  }
  display.print(sPassed);
  if (sdMissing) {
    display.setCursor(0, 49);
    display.print(F("No SD card!"));
  }
  else if (sdError) {
    display.setCursor(0, 49);
    display.print(F("SD error! No log"));
  }
  display.display();
}

void logInit()
{
  // create a new logfile
  sdError = 0;
  char filename[] = "LOGGER00.CSV";
  for (uint8_t i = 0; i < 100; i++) {
    filename[6] = i / 10 + '0';           //These two lines replace the 00 in LOGGER00.CSV with rising numbers if a file already exists
    filename[7] = i % 10 + '0';           //This is waaaay too complicated for me, so thanks Adafruit.
    if (! SD.exists(filename)) {          // only open a new file if it doesn't exist
      logfile = SD.open(filename, FILE_WRITE);
      break;  // leave the loop!
    }
  }
  if (!logfile) {         //Creating the file failed, or LOGGER00 to LOGGER99 are all used
    sdError = 1;
    Serial.println(F("SD error: can't create logfile (card fault, or LOGGER00-99 all used)"));
    return;
  }
  logfile.println(F("millis,voltage,current,power,capacity,energy"));     //This writes the first line to the logfile to name the columns
  logfile.flush();        //This command actually saves the data on the SD card
  checkLogWrite();
  if (!sdError) {
    Serial.print(F("SD: logging to "));
    Serial.println(filename);
  }
}

void logLog()     //This function saves the collected data on the SD card
{
  logfile.print(prevMillis - startMillis);        // milliseconds since start
  logfile.print(", ");                            //A CSV file is a text file with Comma Separated Values. A spreadsheet program will assign every comma separated value to a new column.
  logfile.print(loadvoltage, 3);                  //3 decimals, the INA219 measures in 4mV steps
  logfile.print(", ");
  logfile.print(current_mA);
  logfile.print(", ");
  logfile.print(power_mW);
  logfile.print(", ");
  logfile.print(capacity_mAh);
  logfile.print(", ");
  logfile.print(capacity_mWh);

  logfile.println();                              //A line break will start a new row in a spreadsheet

  logfile.flush();                                //Saving every row, so a power cut only loses the data since the last one
  checkLogWrite();
}

void checkLogWrite()     //Reports a failed write and stops logging
{
  if (logfile.getWriteError()) {
    sdError = 1;
    Serial.println(F("SD error: writing to the logfile failed"));
    logfile.close();
  }
}



/*Copyright (c) 2021 Fabian Hunziker "Moragor"

  Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files
  (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge,
  publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do
  so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
  MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE
  FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
  WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE. */
