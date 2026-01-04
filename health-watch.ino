#include "config.h"

// Declare custom fonts
LV_FONT_DECLARE(liquidCrystal_nor_64);
LV_FONT_DECLARE(liquidCrystal_nor_24);

// Timer and motor configuration
#define uS_TO_S_FACTOR 1000000ULL  // Conversion factor for micro seconds to seconds
#define TIME_TO_SLEEP  5           // Time ESP32 will go to sleep (in seconds)
#define DISPLAY_TIME   5000        // Display on time in milliseconds (3 seconds)
#define MOTOR_PIN      4           // GPIO04 for motor

TTGOClass *watch = nullptr;
RTC_Date currentTime;
RTC_DATA_ATTR int lastVibratedHour = -1;  // Store in RTC memory to persist through deep sleep
bool irq = false;
bool wokeByTouch = false;  // Flag to track if woken by touch
lv_obj_t *timeLabel = nullptr;
lv_obj_t *dateLabel = nullptr;

// Vibrate motor to remind user
void vibrateMotor(int duration_ms = 200) {
    pinMode(MOTOR_PIN, OUTPUT);
    digitalWrite(MOTOR_PIN, HIGH);
    delay(duration_ms);
    digitalWrite(MOTOR_PIN, LOW);
}

// Setup GUI with time display
lv_obj_t *setupGUI()
{
    lv_obj_t *screen = lv_scr_act();
    
    // Create time label with large font
    timeLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(timeLabel, "00:00:00");
    lv_obj_set_style_local_text_font(timeLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &liquidCrystal_nor_64);
    lv_obj_align(timeLabel, screen, LV_ALIGN_CENTER, 0, -30);
    
    // Create date label
    dateLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(dateLabel, "2020-01-01");
    lv_obj_set_style_local_text_font(dateLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &liquidCrystal_nor_24);
    lv_obj_align(dateLabel, screen, LV_ALIGN_CENTER, 0, 30);
    
    return timeLabel;
}

// Update time display
void updateTimeDisplay() {
    currentTime = watch->rtc->getDateTime();
    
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

// Check if hour changed and vibrate if needed
void checkHourChange() {
    currentTime = watch->rtc->getDateTime();
    
    if (lastVibratedHour == -1) {
        // First boot, just initialize without vibrating
        lastVibratedHour = currentTime.hour;
    } else if (lastVibratedHour != currentTime.hour) {
        // Hour changed! Vibrate motor to remind user
        Serial.println("Hour changed! Vibrating motor...");
        vibrateMotor(500);  // Vibrate for 500ms
        lastVibratedHour = currentTime.hour;
    }
}

// Go to deep sleep
void goToSleep() {
    Serial.println("Going to sleep...");
    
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
    // If woken by timer, go back to sleep immediately
    if (!wokeByTouch) {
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
        // 3 seconds passed, go to sleep
        goToSleep();
    }
}
