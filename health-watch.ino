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
bool irq = false;
bool wokeByTouch = false;  // Flag to track if woken by touch
lv_obj_t *timeLabel = nullptr;
lv_obj_t *dateLabel = nullptr;
lv_obj_t *batteryLabel = nullptr;

// Async NTP sync state machine
enum NTPSyncState {
    NTP_IDLE,
    NTP_WIFI_CONNECTING,
    NTP_TIME_WAITING,
    NTP_COMPLETE
};

NTPSyncState ntpState = NTP_IDLE;
unsigned long ntpStateStartTime = 0;
const unsigned long NTP_WIFI_TIMEOUT = 10000;  // 10 seconds
const unsigned long NTP_TIME_TIMEOUT = 5000;   // 5 seconds

// Vibrate motor to remind user
void vibrateMotor(int duration_ms = 200) {
    pinMode(MOTOR_PIN, OUTPUT);
    digitalWrite(MOTOR_PIN, HIGH);
    delay(duration_ms);
    digitalWrite(MOTOR_PIN, LOW);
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
                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
                ntpState = NTP_IDLE;
                // Record this failed attempt hour
                currentTime = watch->rtc->getDateTime();
                lastNTPAttemptHour = currentTime.hour;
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
                
                // Disconnect WiFi to save power
                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
                
                ntpState = NTP_COMPLETE;
            } else if (currentMillis - ntpStateStartTime > NTP_TIME_TIMEOUT) {
                Serial.println("NTP time timeout!");
                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
                ntpState = NTP_IDLE;
                // Record this failed attempt hour
                currentTime = watch->rtc->getDateTime();
                lastNTPAttemptHour = currentTime.hour;
            }
            break;
        }
        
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

// Update time display
void updateTimeDisplay() {
    currentTime = watch->rtc->getDateTime();
    
    // Update battery percentage
    int batteryPercent = watch->power->getBattPercentage();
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
    
    lv_task_handler();
}

// Check if half-hour changed and vibrate if needed (only between 9:00 and 17:30)
void checkHourChange() {
    currentTime = watch->rtc->getDateTime();
    
    // Calculate current half-hour period (0-47, representing 48 half-hours in a day)
    // hour * 2 gives us 0, 2, 4... 46, and we add 1 if minute >= 30
    int currentHalfHour = currentTime.hour * 2 + (currentTime.minute >= 30 ? 1 : 0);
    
    // Check if we're within the notification time window (9:00 to 17:30)
    // 9:00 = 18, 17:30 = 35
    bool inNotificationWindow = (currentHalfHour >= 18 && currentHalfHour <= 35);
    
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
    
    // Ensure WiFi is completely off before sleep
    if (WiFi.getMode() != WIFI_OFF) {
        Serial.println("Turning off WiFi for deep sleep...");
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        delay(100);  // Give WiFi time to shut down
    }
    
    // Reset NTP state for next wake
    ntpState = NTP_IDLE;
    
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
    
    // Check and sync NTP time (once per day)
    checkAndSyncNTP();
    
    // Check if hour changed (and vibrate if needed) - do this even without display
    checkHourChange();
    
    // Only turn on display and GUI if woken by touch
    if (wokeByTouch) {
        // Turn on the backlight
        watch->openBL();
        
        // Initialize LVGL
        watch->lvgl_begin();
        
        // Setup touch interrupt for wakeup detection
        pinMode(TOUCH_INT, INPUT);
        pinMode(AXP202_INT, INPUT_PULLUP);
        attachInterrupt(AXP202_INT, [] {
            irq = true;
        }, FALLING);
        
        // Enable power button interrupt
        watch->power->enableIRQ(AXP202_PEK_SHORTPRESS_IRQ, true);
        watch->power->clearIRQ();
        
        // Setup GUI
        setupGUI();
        
        // Update time display
        updateTimeDisplay();
        
        Serial.println("Watch started. Display will turn off in 3 seconds...");
    } else {
        // Woken by timer - skip display, just check and sleep
        Serial.println("Timer wakeup - checking hour and going back to sleep...");
    }
}

void loop()
{
    // Process async NTP sync in background
    processNTPSync();
    
    // If woken by timer, wait for NTP sync to complete before sleeping
    if (!wokeByTouch) {
        // If NTP sync is in progress, wait for it to complete or timeout
        if (ntpState != NTP_IDLE && ntpState != NTP_COMPLETE) {
            delay(100);
            return;
        }
        goToSleep();
        return;  // Never reached, but for clarity
    }
    
    // If woken by touch, display time for 3 seconds
    static unsigned long startTime = millis();
    unsigned long currentMillis = millis();
    
    // Update display
    if (currentMillis - startTime < DISPLAY_TIME) {
        // Keep updating time for 3 seconds
        updateTimeDisplay();
        lv_task_handler();
        delay(100);
    } else {
        // Wait for NTP sync to complete before sleeping
        if (ntpState != NTP_IDLE && ntpState != NTP_COMPLETE) {
            delay(100);
            return;
        }
        // 3 seconds passed and NTP sync done (or wasn't needed), go to sleep
        goToSleep();
    }
}
