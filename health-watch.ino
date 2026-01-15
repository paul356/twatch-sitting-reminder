#include "config.h"
#include <WiFi.h>

// Declare custom fonts
LV_FONT_DECLARE(liquidCrystal_nor_64);
LV_FONT_DECLARE(liquidCrystal_nor_24);
LV_FONT_DECLARE(robot_light_16);

// Timer and motor configuration
#define uS_TO_S_FACTOR 1000000ULL  // Conversion factor for micro seconds to seconds
#define TIME_TO_SLEEP  10           // Time ESP32 will go to sleep (in seconds)
#define DISPLAY_TIME   10000        // Display on time in milliseconds (3 seconds)
#define MOTOR_PIN      4           // GPIO04 for motor

TTGOClass *watch = nullptr;
RTC_Date currentTime;
RTC_DATA_ATTR int lastVibratedHalfHour = -1;  // Store last half-hour period (hour * 2 + 0 or 1) in RTC memory
RTC_DATA_ATTR int lastSyncDay = -1;       // Store last NTP sync day to persist through deep sleep
RTC_DATA_ATTR int lastNTPAttemptHour = -1;  // Store last NTP attempt hour to prevent frequent retries
//bool irq = false;
bool wokeByTouch = false;  // Flag to track if woken by touch
volatile bool touchInterrupted = false;  // Flag for touch interrupt
bool displayInitialized = false;  // Flag to track if display system is initialized
lv_obj_t *timeLabel = nullptr;
lv_obj_t *dateLabel = nullptr;
lv_obj_t *batteryLabel = nullptr;

// Async NTP sync state machine
enum NTPSyncState {
    NTP_IDLE,
    NTP_WIFI_CONNECTING,
    NTP_TIME_WAITING,
    NTP_FINALIZING,
    NTP_COMPLETE
};

NTPSyncState ntpState = NTP_IDLE;
unsigned long ntpStateStartTime = 0;
const unsigned long NTP_WIFI_TIMEOUT = 8000;   // 8 seconds
const unsigned long NTP_TIME_TIMEOUT = 5000;   // 5 seconds
const unsigned long NTP_FINALIZE_TIMEOUT = 2000; // 3 seconds for WiFi shutdown

// Vibrate motor to remind user
void vibrateMotor(int duration_ms = 200) {
    pinMode(MOTOR_PIN, OUTPUT);
    digitalWrite(MOTOR_PIN, HIGH);
    delay(duration_ms);
    digitalWrite(MOTOR_PIN, LOW);
}

// Shut down WiFi gracefully
void shutdownWiFi() {
    Serial.println("Shutting down WiFi...");
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}

// Start async NTP sync
void startNTPSync() {
    if (ntpState != NTP_IDLE) {
        return;  // Already syncing
    }
    
    Serial.println("Starting async NTP sync...");
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    ntpState = NTP_WIFI_CONNECTING;
    ntpStateStartTime = millis();
}

// Process async NTP sync (call this in loop)
void processNTPSync() {
    if (ntpState == NTP_IDLE || ntpState == NTP_COMPLETE) {
        return;
    }
    
    unsigned long currentMillis = millis();
    
    switch (ntpState) {
        case NTP_WIFI_CONNECTING:
            if (WiFi.status() == WL_CONNECTED) {
                Serial.println("WiFi connected! Configuring NTP...");
                configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER);
                ntpState = NTP_TIME_WAITING;
                ntpStateStartTime = currentMillis;
            } else if (currentMillis - ntpStateStartTime > NTP_WIFI_TIMEOUT) {
                Serial.println("WiFi connection timeout!");
                // Record this failed attempt hour
                currentTime = watch->rtc->getDateTime();
                lastNTPAttemptHour = currentTime.hour;
                // Move to finalize state to gracefully shut down WiFi
                shutdownWiFi();
                ntpState = NTP_FINALIZING;
                ntpStateStartTime = currentMillis;
            }
            break;
            
        case NTP_TIME_WAITING: {
            struct tm timeinfo;
            if (getLocalTime(&timeinfo)) {
                // Successfully got time from NTP
                watch->rtc->setDateTime(timeinfo.tm_year + 1900, 
                                       timeinfo.tm_mon + 1, 
                                       timeinfo.tm_mday, 
                                       timeinfo.tm_hour, 
                                       timeinfo.tm_min, 
                                       timeinfo.tm_sec);
                
                Serial.println("NTP sync successful!");
                Serial.printf("Time set to: %04d-%02d-%02d %02d:%02d:%02d\n",
                              timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
                              timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
                
                // Update last sync day
                lastSyncDay = timeinfo.tm_mday;
                
                // Vibrate briefly to indicate successful sync
                vibrateMotor(100);
                
                // Move to finalize state to gracefully shut down WiFi
                shutdownWiFi();
                ntpState = NTP_FINALIZING;
                ntpStateStartTime = currentMillis;
            } else if (currentMillis - ntpStateStartTime > NTP_TIME_TIMEOUT) {
                Serial.println("NTP time timeout!");
                // Record this failed attempt hour
                currentTime = watch->rtc->getDateTime();
                lastNTPAttemptHour = currentTime.hour;
                // Move to finalize state to gracefully shut down WiFi
                shutdownWiFi();
                ntpState = NTP_FINALIZING;
                ntpStateStartTime = currentMillis;
            }
            break;
        }
        
        case NTP_FINALIZING:
            // Wait for WiFi to shut down completely, or timeout
            if (WiFi.getMode() == WIFI_OFF || currentMillis - ntpStateStartTime > NTP_FINALIZE_TIMEOUT) {
                Serial.println("WiFi shut down complete");
                ntpState = NTP_COMPLETE;
            }
            break;
        
        default:
            break;
    }
}

// Check if NTP sync is needed (once per day, or retry once per hour if failed)
void checkAndSyncNTP() {
    currentTime = watch->rtc->getDateTime();
    
    // Sync if never synced or if day has changed
    if (lastSyncDay == -1 || lastSyncDay != currentTime.day) {
        // Check if we've already attempted this hour (to prevent frequent retries)
        if (lastNTPAttemptHour == -1 || lastNTPAttemptHour != currentTime.hour) {
            Serial.println("Daily NTP sync needed");
            lastNTPAttemptHour = currentTime.hour;
            startNTPSync();
        } else {
            Serial.println("NTP sync already attempted this hour, waiting...");
        }
    } else {
        Serial.println("NTP sync not needed today");
    }
}

// Setup GUI with time display
lv_obj_t *setupGUI()
{
    lv_obj_t *screen = lv_scr_act();
    
    // Set black background color
    lv_obj_set_style_local_bg_color(screen, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_BLACK);
    
    // Create battery label in top right corner
    batteryLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(batteryLabel, "100%");
    lv_obj_set_style_local_text_font(batteryLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &robot_light_16);
    lv_obj_set_style_local_text_color(batteryLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_WHITE);
    lv_obj_align(batteryLabel, screen, LV_ALIGN_IN_TOP_RIGHT, -5, 5);
    
    // Create time label with large font
    timeLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(timeLabel, "00:00:00");
    lv_obj_set_style_local_text_font(timeLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &liquidCrystal_nor_64);
    lv_obj_set_style_local_text_color(timeLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_WHITE);
    lv_obj_align(timeLabel, screen, LV_ALIGN_CENTER, 0, -30);
    
    // Create date label
    dateLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(dateLabel, "2020-01-01");
    lv_obj_set_style_local_text_font(dateLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &liquidCrystal_nor_24);
    lv_obj_set_style_local_text_color(dateLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_WHITE);
    lv_obj_align(dateLabel, screen, LV_ALIGN_CENTER, 0, 30);
    
    return timeLabel;
}

// Initialize display system with all required setup
void initializeDisplay() {
    if (displayInitialized) {
        return;  // Already initialized
    }
    
    Serial.println("Initializing display system...");
    
    // Initialize LVGL
    watch->lvgl_begin();
    
    // Setup GUI
    setupGUI();
    
    // Turn on backlight and update display
    watch->openBL();
    updateTimeDisplay();
    lv_task_handler();
    
    displayInitialized = true;
    Serial.println("Display system initialized");
}

// Calculate battery percentage from voltage using LiPo discharge curve
int getBatteryPercentageFromVoltage() {
    float voltage = watch->power->getBattVoltage() / 1000.0;  // Convert mV to V
    int batteryPercent;
    
    // LiPo battery discharge curve approximation
    if (voltage >= 4.2) {
        batteryPercent = 100;
    } else if (voltage >= 4.0) {
        // 4.2V to 4.0V: 100% to 80%
        batteryPercent = 80 + (int)((voltage - 4.0) / 0.2 * 20);
    } else if (voltage >= 3.7) {
        // 4.0V to 3.7V: 80% to 40%
        batteryPercent = 40 + (int)((voltage - 3.7) / 0.3 * 40);
    } else if (voltage >= 3.5) {
        // 3.7V to 3.5V: 40% to 10%
        batteryPercent = 10 + (int)((voltage - 3.5) / 0.2 * 30);
    } else if (voltage >= 3.3) {
        // 3.5V to 3.3V: 10% to 0%
        batteryPercent = (int)((voltage - 3.3) / 0.2 * 10);
    } else {
        batteryPercent = 0;
    }
    
    return batteryPercent;
}

// Update time display
void updateTimeDisplay() {
    currentTime = watch->rtc->getDateTime();
    
    // Get battery percentage
    int batteryPercent = getBatteryPercentageFromVoltage();
    
    char batteryStr[8];
    snprintf(batteryStr, sizeof(batteryStr), "%d%%", batteryPercent);
    lv_label_set_text(batteryLabel, batteryStr);
    lv_obj_align(batteryLabel, lv_scr_act(), LV_ALIGN_IN_TOP_RIGHT, -5, 5);
    
    // Format time string
    char timeStr[16];
    snprintf(timeStr, sizeof(timeStr), "%02d:%02d:%02d", 
             currentTime.hour, currentTime.minute, currentTime.second);
    lv_label_set_text(timeLabel, timeStr);
    lv_obj_align(timeLabel, lv_scr_act(), LV_ALIGN_CENTER, 0, -30);
    
    // Format date string
    char dateStr[32];
    snprintf(dateStr, sizeof(dateStr), "%04d-%02d-%02d", 
             currentTime.year, currentTime.month, currentTime.day);
    lv_label_set_text(dateLabel, dateStr);
    lv_obj_align(dateLabel, lv_scr_act(), LV_ALIGN_CENTER, 0, 30);
}

// Check if half-hour changed and vibrate if needed (only between 9:00 and 17:30)
void checkHourChange() {
    currentTime = watch->rtc->getDateTime();
    
    // Calculate current half-hour period (0-47, representing 48 half-hours in a day)
    // hour * 2 gives us 0, 2, 4... 46, and we add 1 if minute >= 30
    int currentHalfHour = currentTime.hour * 2 + (currentTime.minute >= 30 ? 1 : 0);
    
    // Check if we're within the notification time window (9:00 to 17:30)
    // 9:00 = 18, 22:30 = 45
    bool inNotificationWindow = (currentHalfHour >= 18 && currentHalfHour <= 45);
    
    if (lastVibratedHalfHour == -1) {
        // First boot, just initialize without vibrating
        lastVibratedHalfHour = currentHalfHour;
    } else if (inNotificationWindow && currentHalfHour != lastVibratedHalfHour) {
        // Half-hour changed and we're in notification window! Vibrate motor to remind user
        Serial.printf("Half-hour reminder at %02d:%02d! Vibrating motor...\n", currentTime.hour, currentTime.minute);
        vibrateMotor(600);
        lastVibratedHalfHour = currentHalfHour;
    } else if (!inNotificationWindow && currentHalfHour != lastVibratedHalfHour) {
        // Outside notification window - update tracking to prevent duplicate vibrations
        lastVibratedHalfHour = currentHalfHour;
    }
}

// Go to deep sleep
void goToSleep() {
    Serial.println("Going to sleep...");
    
    // Reset NTP state for next wake
    ntpState = NTP_IDLE;

    // Close BL
    watch->closeBL();
    // Set screen and touch to sleep mode
    watch->displaySleep();
    
    // Power off display and other peripherals
    watch->powerOff();
    
    // Configure timer wakeup
    esp_sleep_enable_timer_wakeup(uS_TO_S_FACTOR * TIME_TO_SLEEP);
    
    // Configure touch screen wakeup
    esp_sleep_enable_ext1_wakeup(GPIO_SEL_38, ESP_EXT1_WAKEUP_ALL_LOW);
    
    // Enter deep sleep
    esp_deep_sleep_start();
}

void setup()
{
    Serial.begin(115200);
    
    // Determine wakeup cause
    esp_sleep_wakeup_cause_t wakeup_reason = esp_sleep_get_wakeup_cause();
    
    // Check if woken by touch screen (EXT1)
    if (wakeup_reason == ESP_SLEEP_WAKEUP_EXT1) {
        wokeByTouch = true;
        Serial.println("Woken by touch screen");
    } else if (wakeup_reason == ESP_SLEEP_WAKEUP_TIMER) {
        wokeByTouch = false;
        Serial.println("Woken by timer");
    } else {
        // First boot or other wakeup source
        wokeByTouch = true;
        Serial.println("First boot or power on");
    }
    
    // Get TTGOClass instance
    watch = TTGOClass::getWatch();
    
    // Initialize the hardware
    watch->begin();
    
    // Setup motor pin
    pinMode(MOTOR_PIN, OUTPUT);
    digitalWrite(MOTOR_PIN, LOW);
    
    // Setup touch interrupt for touch detection (always enabled)
    pinMode(TOUCH_INT, INPUT_PULLUP);
    attachInterrupt(TOUCH_INT, [] {
        touchInterrupted = true;
    }, FALLING);
    
    // Only initialize display if woken by touch
    if (wokeByTouch) {
        initializeDisplay();
        Serial.println("Watch started. Display will turn off in 10 seconds...");
    } else {
        // Woken by timer - display not initialized, waiting for touch
        Serial.println("Timer wakeup - display off, waiting for touch or processing tasks...");
    }

    // Check and sync NTP time (once per day) - non-blocking async
    checkAndSyncNTP();
}

void loop()
{
    static unsigned long startTime = millis();
    static bool hourCheckDone = false;  // Track if hour check completed
    static unsigned long tick = 0;

    unsigned long currentMillis = millis();
    
    // Check for touch interrupt
    if (touchInterrupted) {
        touchInterrupted = false;  // Clear the flag

        // Read touch coordinates to clear the touch controller interrupt
        int16_t x, y;
        watch->getTouch(x, y);
        
        // Initialize display if not already done (e.g., woken by timer)
        if (!displayInitialized) {
            initializeDisplay();
            Serial.println("Touch interrupt - initialize display");
            startTime = currentMillis;  // Start display timer
        } else {
            // Touch detected while display is on - extend display time
            Serial.println("Touch interrupt - extending display time");
            startTime = currentMillis;  // Reset display timer
        }
    }

    // Process async NTP sync in background
    processNTPSync();
    if (!hourCheckDone && (ntpState == NTP_IDLE || ntpState == NTP_COMPLETE))
    {
        checkHourChange();
        hourCheckDone = true;
    }

    // Update display if active
    if (displayInitialized && currentMillis - startTime < DISPLAY_TIME) {
        // Keep updating time for display duration
        if (tick % 2 == 0) {
            // Update every 100ms
            updateTimeDisplay();
            lv_task_handler();
        }
        delay(50);
    } else if (ntpState != NTP_IDLE && ntpState != NTP_COMPLETE) {
        // Not syncing, display off - can sleep if conditions met
        delay(50);
    } else {
        goToSleep();
    }

    tick++;
}
