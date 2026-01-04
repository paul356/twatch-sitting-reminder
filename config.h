// => Hardware select
// #define LILYGO_WATCH_2019_WITH_TOUCH     // To use T-Watch2019 with touchscreen, please uncomment this line
// #define LILYGO_WATCH_2019_NO_TOUCH          // To use T-Watch2019 Not touchscreen , please uncomment this line
#define LILYGO_WATCH_2020_V1             //To use T-Watch2020, please uncomment this line
// #define LILYGO_WATCH_2020_V2             //To use T-Watch2020 V2, please uncomment this line
// #define LILYGO_WATCH_2020_V3             //To use T-Watch2020 V3, please uncomment this line


// NOT SUPPORT ...
//// #define LILYGO_WATCH_BLOCK
// NOT SUPPORT ...

// => Function select
#define LILYGO_WATCH_LVGL                   //To use LVGL, you need to enable the macro LVGL

// WiFi credentials for NTP sync
#define WIFI_SSID     "YOUR-WIFI"      // Change this to your WiFi SSID
#define WIFI_PASSWORD "YOUR-PASSWORD"  // Change this to your WiFi password

// NTP Configuration
#define NTP_SERVER    "pool.ntp.org"        // NTP server
#define GMT_OFFSET_SEC 28800                 // GMT offset in seconds (UTC+8 = 8 * 3600 = 28800)
#define DAYLIGHT_OFFSET_SEC 0                // Daylight saving offset in seconds (3600 for 1 hour)

#include <LilyGoWatch.h>