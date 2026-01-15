#include "config.h"
#include <WiFi.h>

// Declare custom fonts
LV_FONT_DECLARE(liquidCrystal_nor_64);
LV_FONT_DECLARE(liquidCrystal_nor_24);
LV_FONT_DECLARE(robot_light_16);

// Declare background images
LV_IMG_DECLARE(clock_face1);
LV_IMG_DECLARE(clock_face2);

// Timer and motor configuration
#define uS_TO_S_FACTOR 1000000ULL // Conversion factor for micro seconds to seconds
#define TIME_TO_SLEEP 10          // Time ESP32 will go to sleep (in seconds)
#define DISPLAY_TIME 10000        // Display on time in milliseconds (3 seconds)
#define MOTOR_PIN 4               // GPIO04 for motor

TTGOClass *watch = nullptr;
RTC_Date currentTime;
RTC_DATA_ATTR int lastVibratedHalfHour = -1; // Store last half-hour period (hour * 2 + 0 or 1) in RTC memory
RTC_DATA_ATTR int lastSyncDay = -1;          // Store last NTP sync day to persist through deep sleep
RTC_DATA_ATTR int lastNTPAttemptHour = -1;   // Store last NTP attempt hour to prevent frequent retries
// bool irq = false;
bool wokeByTouch = false;               // Flag to track if woken by touch
volatile bool touchInterrupted = false; // Flag for touch interrupt
bool displayInitialized = false;        // Flag to track if display system is initialized
lv_obj_t *backgroundContainer = nullptr;
lv_obj_t *backgroundImg1 = nullptr; // First background image
lv_obj_t *backgroundImg2 = nullptr; // Second background image
lv_obj_t *hourHand = nullptr;
lv_obj_t *minuteHand = nullptr;
lv_obj_t *secondHand = nullptr;
lv_obj_t *hourTip = nullptr;
lv_obj_t *minuteTip = nullptr;
lv_obj_t *secondTip = nullptr;
lv_obj_t *batteryLabel = nullptr;
lv_obj_t *dateLabel = nullptr;
lv_obj_t *yearLabel = nullptr;
lv_obj_t *syncStatusLabel = nullptr;
lv_obj_t *hourMarkers[12] = {nullptr}; // Array to store hour marker objects (labels and lines)

// Static point arrays for clock hands (allocated once)
static lv_point_t hourPoints[2];
static lv_point_t minutePoints[2];
static lv_point_t secondPoints[2];

// Static point arrays for hour line markers (8 lines for non-labeled hours)
static lv_point_t hourLinePoints[8][2];

// Async NTP sync state machine
enum NTPSyncState
{
    NTP_IDLE,
    NTP_WIFI_CONNECTING,
    NTP_TIME_WAITING,
    NTP_FINALIZING,
    NTP_COMPLETE
};

NTPSyncState ntpState = NTP_IDLE;
unsigned long ntpStateStartTime = 0;
const unsigned long NTP_WIFI_TIMEOUT = 8000;     // 8 seconds
const unsigned long NTP_TIME_TIMEOUT = 5000;     // 5 seconds
const unsigned long NTP_FINALIZE_TIMEOUT = 2000; // 3 seconds for WiFi shutdown

// Vibrate motor to remind user
void vibrateMotor(int duration_ms = 200)
{
    pinMode(MOTOR_PIN, OUTPUT);
    digitalWrite(MOTOR_PIN, HIGH);
    delay(duration_ms);
    digitalWrite(MOTOR_PIN, LOW);
}

// Shut down WiFi gracefully
void shutdownWiFi()
{
    Serial.println("Shutting down WiFi...");
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}

// Start async NTP sync
void startNTPSync()
{
    if (ntpState != NTP_IDLE)
    {
        return; // Already syncing
    }

    Serial.println("Starting async NTP sync...");
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    ntpState = NTP_WIFI_CONNECTING;
    ntpStateStartTime = millis();
}

// Process async NTP sync (call this in loop)
void processNTPSync()
{
    if (ntpState == NTP_IDLE || ntpState == NTP_COMPLETE)
    {
        return;
    }

    unsigned long currentMillis = millis();

    switch (ntpState)
    {
    case NTP_WIFI_CONNECTING:
        if (WiFi.status() == WL_CONNECTED)
        {
            Serial.println("WiFi connected! Configuring NTP...");
            configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER);
            ntpState = NTP_TIME_WAITING;
            ntpStateStartTime = currentMillis;
        }
        else if (currentMillis - ntpStateStartTime > NTP_WIFI_TIMEOUT)
        {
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
        if (getLocalTime(&timeinfo))
        {
            // Successfully got time from NTP
            watch->rtc->setDateTime(timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday, timeinfo.tm_hour,
                                    timeinfo.tm_min, timeinfo.tm_sec);

            Serial.println("NTP sync successful!");
            Serial.printf("Time set to: %04d-%02d-%02d %02d:%02d:%02d\n", timeinfo.tm_year + 1900, timeinfo.tm_mon + 1,
                          timeinfo.tm_mday, timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);

            // Update last sync day
            lastSyncDay = timeinfo.tm_mday;

            // Vibrate briefly to indicate successful sync
            vibrateMotor(100);

            // Move to finalize state to gracefully shut down WiFi
            shutdownWiFi();
            ntpState = NTP_FINALIZING;
            ntpStateStartTime = currentMillis;
        }
        else if (currentMillis - ntpStateStartTime > NTP_TIME_TIMEOUT)
        {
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
        if (WiFi.getMode() == WIFI_OFF || currentMillis - ntpStateStartTime > NTP_FINALIZE_TIMEOUT)
        {
            Serial.println("WiFi shut down complete");
            ntpState = NTP_COMPLETE;
        }
        break;

    default:
        break;
    }
}

// Check if NTP sync is needed (once per day, or retry once per hour if failed)
void checkAndSyncNTP()
{
    currentTime = watch->rtc->getDateTime();

    // Sync if never synced or if day has changed
    if (lastSyncDay == -1 || lastSyncDay != currentTime.day)
    {
        // Check if we've already attempted this hour (to prevent frequent retries)
        if (lastNTPAttemptHour == -1 || lastNTPAttemptHour != currentTime.hour)
        {
            Serial.println("Daily NTP sync needed");
            lastNTPAttemptHour = currentTime.hour;
            startNTPSync();
        }
        else
        {
            Serial.println("NTP sync already attempted this hour, waiting...");
        }
    }
    else
    {
        Serial.println("NTP sync not needed today");
    }
}

// Setup GUI with analog clock
lv_obj_t *setupGUI()
{
    lv_obj_t *screen = lv_scr_act();

    // Set black background color
    lv_obj_set_style_local_bg_color(screen, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_BLACK);

    // Create container for background with circular mask (240px diameter)
    backgroundContainer = lv_obj_create(screen, nullptr);
    lv_obj_set_size(backgroundContainer, 240, 240);
    lv_obj_align(backgroundContainer, screen, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_local_radius(backgroundContainer, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_RADIUS_CIRCLE);
    lv_obj_set_style_local_clip_corner(backgroundContainer, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, true);
    lv_obj_set_style_local_border_width(backgroundContainer, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, 0);
    lv_obj_set_style_local_pad_all(backgroundContainer, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, 0);

    // Create both background images (pre-initialized)
    backgroundImg1 = lv_img_create(backgroundContainer, nullptr);
    lv_img_set_src(backgroundImg1, &clock_face1);
    lv_obj_align(backgroundImg1, backgroundContainer, LV_ALIGN_CENTER, 0, 0);

    backgroundImg2 = lv_img_create(backgroundContainer, nullptr);
    lv_img_set_src(backgroundImg2, &clock_face2);
    lv_obj_align(backgroundImg2, backgroundContainer, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_hidden(backgroundImg2, true); // Start with second image hidden

    // Clock parameters (adjust based on your display)
    int centerX = 120; // Screen center X (240/2)
    int centerY = 120; // Screen center Y (240/2)

    // Draw hour markers on the clock face
    int markerRadius = 108;    // Distance from center to hour markers (closer to 120px radius edge)
    int lineStartRadius = 110; // Start of hour line markers
    int lineEndRadius = 118;   // End of hour line markers (close to 120px radius)

    for (int hour = 0; hour < 12; hour++)
    {
        float angle = (hour * 30.0 - 90.0) * 3.14159 / 180.0; // 30° per hour, -90° for 12 o'clock at top
        int markerX = centerX + (int)(markerRadius * cos(angle));
        int markerY = centerY + (int)(markerRadius * sin(angle));

        // Display numbers for 12, 3, 6, 9
        if (hour == 0 || hour == 3 || hour == 6 || hour == 9)
        {
            lv_obj_t *hourLabel = lv_label_create(screen, nullptr);
            const char *hourText;
            if (hour == 0)
                hourText = "12";
            else if (hour == 3)
                hourText = "3";
            else if (hour == 6)
                hourText = "6";
            else
                hourText = "9";

            lv_label_set_text(hourLabel, hourText);
            lv_obj_set_style_local_text_font(hourLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &liquidCrystal_nor_24);
            lv_obj_set_style_local_text_color(hourLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_RED);
            
            // Center the label at the marker position by considering its width and height
            lv_obj_align(hourLabel, screen, LV_ALIGN_CENTER, 
                        markerX - centerX, markerY - centerY);
            hourMarkers[hour] = hourLabel; // Store reference
        }
        else
        {
            // Draw short lines for other hours
            // Map hour to line index (skip 0,3,6,9)
            int lineIdx = hour - (hour > 9 ? 4 : (hour > 6 ? 3 : (hour > 3 ? 2 : 1)));
            hourLinePoints[lineIdx][0].x = centerX + (int)(lineStartRadius * cos(angle));
            hourLinePoints[lineIdx][0].y = centerY + (int)(lineStartRadius * sin(angle));
            hourLinePoints[lineIdx][1].x = centerX + (int)(lineEndRadius * cos(angle));
            hourLinePoints[lineIdx][1].y = centerY + (int)(lineEndRadius * sin(angle));

            lv_obj_t *hourLine = lv_line_create(screen, nullptr);
            lv_line_set_points(hourLine, hourLinePoints[lineIdx], 2);
            lv_line_set_auto_size(hourLine, true);
            lv_obj_set_style_local_line_width(hourLine, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, 2);
            lv_obj_set_style_local_line_color(hourLine, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_RED);
            lv_obj_set_style_local_line_rounded(hourLine, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, true);
            hourMarkers[hour] = hourLine; // Store reference
        }
    }

    // Create hour hand (line) - using absolute screen coordinates
    hourPoints[0] = {centerX, centerY};
    hourPoints[1] = {centerX, centerY - 50};
    hourHand = lv_line_create(screen, nullptr);
    lv_line_set_points(hourHand, hourPoints, 2);
    lv_line_set_auto_size(hourHand, true);
    lv_obj_set_style_local_line_width(hourHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, 4);
    lv_obj_set_style_local_line_color(hourHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_BLUE);
    lv_obj_set_style_local_line_rounded(hourHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, true);
    lv_obj_set_click(hourHand, false);

    // Create minute hand (line) - using absolute screen coordinates
    minutePoints[0] = {centerX, centerY};
    minutePoints[1] = {centerX, centerY - 70};
    minuteHand = lv_line_create(screen, nullptr);
    lv_line_set_points(minuteHand, minutePoints, 2);
    lv_line_set_auto_size(minuteHand, true);
    lv_obj_set_style_local_line_width(minuteHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, 3);
    lv_obj_set_style_local_line_color(minuteHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_GREEN);
    lv_obj_set_style_local_line_rounded(minuteHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, true);
    lv_obj_set_click(minuteHand, false);

    // Create second hand (line) - using absolute screen coordinates
    secondPoints[0] = {centerX, centerY};
    secondPoints[1] = {centerX, centerY - 80};
    secondHand = lv_line_create(screen, nullptr);
    lv_line_set_points(secondHand, secondPoints, 2);
    lv_line_set_auto_size(secondHand, true);
    lv_obj_set_style_local_line_width(secondHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, 2);
    lv_obj_set_style_local_line_color(secondHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_RED);
    lv_obj_set_style_local_line_rounded(secondHand, LV_LINE_PART_MAIN, LV_STATE_DEFAULT, true);
    lv_obj_set_click(secondHand, false);

    // Create hour hand tip (blue circle)
    hourTip = lv_obj_create(screen, nullptr);
    lv_obj_set_size(hourTip, 12, 12);
    lv_obj_set_style_local_radius(hourTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_RADIUS_CIRCLE);
    lv_obj_set_style_local_bg_color(hourTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_BLUE);
    lv_obj_set_style_local_border_width(hourTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, 0);

    // Create minute hand tip (green circle)
    minuteTip = lv_obj_create(screen, nullptr);
    lv_obj_set_size(minuteTip, 10, 10);
    lv_obj_set_style_local_radius(minuteTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_RADIUS_CIRCLE);
    lv_obj_set_style_local_bg_color(minuteTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_GREEN);
    lv_obj_set_style_local_border_width(minuteTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, 0);

    // Create second hand tip (red circle)
    secondTip = lv_obj_create(screen, nullptr);
    lv_obj_set_size(secondTip, 8, 8);
    lv_obj_set_style_local_radius(secondTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_RADIUS_CIRCLE);
    lv_obj_set_style_local_bg_color(secondTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_RED);
    lv_obj_set_style_local_border_width(secondTip, LV_OBJ_PART_MAIN, LV_STATE_DEFAULT, 0);

    // Create battery label in top right corner (outside the circular mask)
    batteryLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(batteryLabel, "100%");
    lv_obj_set_style_local_text_font(batteryLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &robot_light_16);
    lv_obj_set_style_local_text_color(batteryLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_WHITE);
    lv_obj_align(batteryLabel, screen, LV_ALIGN_IN_TOP_RIGHT, -5, 5);

    // Create date label in top left corner
    dateLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(dateLabel, "01/15");
    lv_obj_set_style_local_text_font(dateLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &robot_light_16);
    lv_obj_set_style_local_text_color(dateLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_WHITE);
    lv_obj_align(dateLabel, screen, LV_ALIGN_IN_TOP_LEFT, 5, 5);

    // Create year label in bottom left corner
    yearLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(yearLabel, "2026");
    lv_obj_set_style_local_text_font(yearLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &robot_light_16);
    lv_obj_set_style_local_text_color(yearLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_WHITE);
    lv_obj_align(yearLabel, screen, LV_ALIGN_IN_BOTTOM_LEFT, 5, -5);

    // Create sync status label in bottom right corner
    syncStatusLabel = lv_label_create(screen, nullptr);
    lv_label_set_text(syncStatusLabel, "Skew");
    lv_obj_set_style_local_text_font(syncStatusLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, &robot_light_16);
    lv_obj_set_style_local_text_color(syncStatusLabel, LV_LABEL_PART_MAIN, LV_STATE_DEFAULT, LV_COLOR_WHITE);
    lv_obj_align(syncStatusLabel, screen, LV_ALIGN_IN_BOTTOM_RIGHT, -5, -5);

    return screen;
}

// Initialize display system with all required setup
void initializeDisplay()
{
    if (displayInitialized)
    {
        return; // Already initialized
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
int getBatteryPercentageFromVoltage()
{
    float voltage = watch->power->getBattVoltage() / 1000.0; // Convert mV to V
    int batteryPercent;

    // LiPo battery discharge curve approximation
    if (voltage >= 4.2)
    {
        batteryPercent = 100;
    }
    else if (voltage >= 4.0)
    {
        // 4.2V to 4.0V: 100% to 80%
        batteryPercent = 80 + (int)((voltage - 4.0) / 0.2 * 20);
    }
    else if (voltage >= 3.7)
    {
        // 4.0V to 3.7V: 80% to 40%
        batteryPercent = 40 + (int)((voltage - 3.7) / 0.3 * 40);
    }
    else if (voltage >= 3.5)
    {
        // 3.7V to 3.5V: 40% to 10%
        batteryPercent = 10 + (int)((voltage - 3.5) / 0.2 * 30);
    }
    else if (voltage >= 3.3)
    {
        // 3.5V to 3.3V: 10% to 0%
        batteryPercent = (int)((voltage - 3.3) / 0.2 * 10);
    }
    else
    {
        batteryPercent = 0;
    }

    return batteryPercent;
}

// Update analog clock display
void updateTimeDisplay()
{
    currentTime = watch->rtc->getDateTime();

    // Get battery percentage
    int batteryPercent = getBatteryPercentageFromVoltage();

    char batteryStr[8];
    snprintf(batteryStr, sizeof(batteryStr), "%d%%", batteryPercent);
    lv_label_set_text(batteryLabel, batteryStr);
    lv_obj_align(batteryLabel, lv_scr_act(), LV_ALIGN_IN_TOP_RIGHT, -5, 5);

    // Update date label
    char dateStr[16];
    snprintf(dateStr, sizeof(dateStr), "%02d/%02d", currentTime.month, currentTime.day);
    lv_label_set_text(dateLabel, dateStr);
    lv_obj_align(dateLabel, lv_scr_act(), LV_ALIGN_IN_TOP_LEFT, 5, 5);

    // Update year label
    char yearStr[8];
    snprintf(yearStr, sizeof(yearStr), "%04d", currentTime.year);
    lv_label_set_text(yearLabel, yearStr);
    lv_obj_align(yearLabel, lv_scr_act(), LV_ALIGN_IN_BOTTOM_LEFT, 5, -5);

    // Update sync status label
    if (lastSyncDay == currentTime.day) {
        lv_label_set_text(syncStatusLabel, "Synced");
    } else {
        lv_label_set_text(syncStatusLabel, "Skew");
    }
    lv_obj_align(syncStatusLabel, lv_scr_act(), LV_ALIGN_IN_BOTTOM_RIGHT, -5, -5);

    // Toggle background visibility only when second changes
    if ((currentTime.second & 0x1) == 0)
    {
        if ((currentTime.second & 0x2) == 0) {
            lv_obj_set_hidden(backgroundImg1, false);
            lv_obj_set_hidden(backgroundImg2, true);
        } else {
            lv_obj_set_hidden(backgroundImg1, true);
            lv_obj_set_hidden(backgroundImg2, false);
        }

        // Bring hour markers and clock hands to foreground after background change
        for (int i = 0; i < 12; i++) {
            if (hourMarkers[i] != nullptr) {
                lv_obj_move_foreground(hourMarkers[i]);
            }
        }
        lv_obj_move_foreground(hourHand);
        lv_obj_move_foreground(minuteHand);
        lv_obj_move_foreground(secondHand);
        lv_obj_move_foreground(hourTip);
        lv_obj_move_foreground(minuteTip);
        lv_obj_move_foreground(secondTip);
    }

    // Clock parameters
    int centerX = 120;
    int centerY = 120;
    int hourLength = 50;
    int minuteLength = 70;
    int secondLength = 80;

    // Calculate angles (12 o'clock = 0°, clockwise)
    // LVGL uses degrees, 0° = 3 o'clock, so we subtract 90° to make 0° = 12 o'clock
    float secondAngle = (currentTime.second * 6.0 - 90.0) * 3.14159 / 180.0; // 6° per second
    float minuteAngle =
        ((currentTime.minute + currentTime.second / 60.0) * 6.0 - 90.0) * 3.14159 / 180.0; // 6° per minute
    float hourAngle =
        ((currentTime.hour % 12 + currentTime.minute / 60.0) * 30.0 - 90.0) * 3.14159 / 180.0; // 30° per hour

    // Calculate hand endpoints using absolute screen coordinates
    hourPoints[0] = {centerX, centerY};
    hourPoints[1].x = centerX + (int)(hourLength * cos(hourAngle));
    hourPoints[1].y = centerY + (int)(hourLength * sin(hourAngle));

    minutePoints[0] = {centerX, centerY};
    minutePoints[1].x = centerX + (int)(minuteLength * cos(minuteAngle));
    minutePoints[1].y = centerY + (int)(minuteLength * sin(minuteAngle));

    secondPoints[0] = {centerX, centerY};
    secondPoints[1].x = centerX + (int)(secondLength * cos(secondAngle));
    secondPoints[1].y = centerY + (int)(secondLength * sin(secondAngle));

    // Update hand positions using lv_line_set_points (no need to delete and recreate)
    lv_line_set_points(hourHand, hourPoints, 2);
    lv_line_set_points(minuteHand, minutePoints, 2);
    lv_line_set_points(secondHand, secondPoints, 2);

    // Position tips at the end of hands (absolute screen coordinates)
    lv_obj_set_pos(hourTip, hourPoints[1].x - 6, hourPoints[1].y - 6);
    lv_obj_set_pos(minuteTip, minutePoints[1].x - 5, minutePoints[1].y - 5);
    lv_obj_set_pos(secondTip, secondPoints[1].x - 4, secondPoints[1].y - 4);
}

// Check if half-hour changed and vibrate if needed (only between 9:00 and 17:30)
void checkHourChange()
{
    currentTime = watch->rtc->getDateTime();

    // Calculate current half-hour period (0-47, representing 48 half-hours in a day)
    // hour * 2 gives us 0, 2, 4... 46, and we add 1 if minute >= 30
    int currentHalfHour = currentTime.hour * 2 + (currentTime.minute >= 30 ? 1 : 0);

    // Check if we're within the notification time window (9:00 to 17:30)
    // 9:00 = 18, 22:30 = 45
    bool inNotificationWindow = (currentHalfHour >= 18 && currentHalfHour <= 45);

    if (lastVibratedHalfHour == -1)
    {
        // First boot, just initialize without vibrating
        lastVibratedHalfHour = currentHalfHour;
    }
    else if (inNotificationWindow && currentHalfHour != lastVibratedHalfHour)
    {
        // Half-hour changed and we're in notification window! Vibrate motor to remind user
        Serial.printf("Half-hour reminder at %02d:%02d! Vibrating motor...\n", currentTime.hour, currentTime.minute);
        vibrateMotor(600);
        lastVibratedHalfHour = currentHalfHour;
    }
    else if (!inNotificationWindow && currentHalfHour != lastVibratedHalfHour)
    {
        // Outside notification window - update tracking to prevent duplicate vibrations
        lastVibratedHalfHour = currentHalfHour;
    }
}

// Go to deep sleep
void goToSleep()
{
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
    if (wakeup_reason == ESP_SLEEP_WAKEUP_EXT1)
    {
        wokeByTouch = true;
        Serial.println("Woken by touch screen");
    }
    else if (wakeup_reason == ESP_SLEEP_WAKEUP_TIMER)
    {
        wokeByTouch = false;
        Serial.println("Woken by timer");
    }
    else
    {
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
    attachInterrupt(TOUCH_INT, [] { touchInterrupted = true; }, FALLING);

    // Only initialize display if woken by touch
    if (wokeByTouch)
    {
        initializeDisplay();
        Serial.println("Watch started. Display will turn off in 10 seconds...");
    }
    else
    {
        // Woken by timer - display not initialized, waiting for touch
        Serial.println("Timer wakeup - display off, waiting for touch or processing tasks...");
    }

    // Check and sync NTP time (once per day) - non-blocking async
    checkAndSyncNTP();
}

void loop()
{
    static unsigned long startTime = millis();
    static bool hourCheckDone = false; // Track if hour check completed
    static unsigned long tick = 0;

    unsigned long currentMillis = millis();

    // Check for touch interrupt
    if (touchInterrupted)
    {
        touchInterrupted = false; // Clear the flag

        // Read touch coordinates to clear the touch controller interrupt
        int16_t x, y;
        watch->getTouch(x, y);

        // Initialize display if not already done (e.g., woken by timer)
        if (!displayInitialized)
        {
            initializeDisplay();
            Serial.println("Touch interrupt - initialize display");
            startTime = currentMillis; // Start display timer
        }
        else
        {
            // Touch detected while display is on - extend display time
            Serial.println("Touch interrupt - extending display time");
            startTime = currentMillis; // Reset display timer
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
    if (displayInitialized && currentMillis - startTime < DISPLAY_TIME)
    {
        // Keep updating time for display duration
        if (tick % 2 == 0)
        {
            // Update every 100ms
            updateTimeDisplay();
            lv_task_handler();
        }
        delay(50);
    }
    else if (ntpState != NTP_IDLE && ntpState != NTP_COMPLETE)
    {
        // Not syncing, display off - can sleep if conditions met
        delay(50);
    }
    else
    {
        goToSleep();
    }

    tick++;
}
