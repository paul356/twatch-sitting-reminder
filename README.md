# Health Watch

An Arduino-based smartwatch firmware for LILYGO T-Watch 2020 featuring an analog clock display, automatic time synchronization, and periodic health reminders.

## Features

- **Analog Clock Display**: Beautiful circular clock face with hour, minute, and second hands
- **Automatic NTP Time Sync**: Daily WiFi-based time synchronization to keep accurate time
- **Half-Hour Reminders**: Vibration alerts every 30 minutes during work hours (9:00 AM - 5:30 PM)
- **Battery Monitoring**: Real-time battery percentage display with LiPo discharge curve calculation
- **Power Efficient**: Deep sleep mode with touch-to-wake functionality
- **Custom Fonts**: Includes LiquidCrystal and Robot Light fonts for display
- **Dual Background Images**: Animated clock face backgrounds

## Hardware Requirements

- LILYGO T-Watch 2020 V1 (or compatible model)
- ESP32-based smartwatch with:
  - Touch screen display (240x240)
  - RTC (Real-Time Clock)
  - Vibration motor
  - WiFi capability

## Installation

1. **Install Arduino IDE** with ESP32 board support
2. **Install required libraries**:
   - LilyGo Watch Library
   - LVGL (Light and Versatile Graphics Library)
3. **Configure WiFi credentials** in `config.h`:
   ```cpp
   #define WIFI_SSID     "YOUR-WIFI"
   #define WIFI_PASSWORD "YOUR-PASSWORD"
   ```
4. **Select your hardware** in `config.h` (default is T-Watch 2020 V1)
5. **Upload** the `health-watch.ino` sketch to your device

## Configuration

### Hardware Selection (`config.h`)

Uncomment the appropriate line for your device:
- `LILYGO_WATCH_2020_V1` (default)
- `LILYGO_WATCH_2020_V2`
- `LILYGO_WATCH_2020_V3`
- `LILYGO_WATCH_2019_WITH_TOUCH`
- `LILYGO_WATCH_2019_NO_TOUCH`

### Time Zone Settings (`config.h`)

Adjust the GMT offset for your timezone:
```cpp
#define GMT_OFFSET_SEC 28800        // UTC+8 (default)
#define DAYLIGHT_OFFSET_SEC 0       // Daylight saving offset
```

### Power Management (`health-watch.ino`)

- `TIME_TO_SLEEP`: Wake interval in seconds (default: 10s)
- `DISPLAY_TIME`: Display on duration in milliseconds (default: 10000ms)

### Reminder Window

Modify half-hour reminder active hours in `checkHourChange()`:
```cpp
// Default: 9:00 AM to 5:30 PM
bool inNotificationWindow = (currentHalfHour >= 18 && currentHalfHour <= 45);
```

## Usage

1. **Wake the watch**: Tap the screen to activate the display
2. **View information**:
   - Top left: Current date (MM/DD)
   - Top right: Battery percentage
   - Bottom left: Current year
   - Bottom right: Sync status (Synced/Skew)
3. **Auto sleep**: Display turns off after 10 seconds of inactivity
4. **Time sync**: Automatic daily NTP synchronization (indicated by brief vibration on success)
5. **Health reminders**: Vibration alerts every 30 minutes during work hours

## File Structure

```
health-watch/
├── health-watch.ino          # Main firmware code
├── config.h                  # Hardware and WiFi configuration
├── clock_face1.c             # Background image 1
├── clock_face2.c             # Background image 2
├── liquidCrystal_nor_24.c    # 24pt LiquidCrystal font
├── liquidCrystal_nor_64.c    # 64pt LiquidCrystal font
└── robot_light_16.c          # 16pt Robot Light font
```

## Power Management

The watch uses ESP32 deep sleep to conserve battery:
- **Timer Wake**: Every 10 seconds for background tasks
- **Touch Wake**: Instant wake on screen tap
- **Display Off**: Automatic sleep when idle

Battery status is calculated using a LiPo discharge curve for accurate percentage display.

## NTP Synchronization

The firmware performs non-blocking WiFi-based time synchronization:
- **Frequency**: Once per day
- **Retry Logic**: Hourly retry on failure
- **Timeout**: 8s WiFi connection, 5s NTP response
- **Feedback**: Vibration on successful sync

## Troubleshooting

**Display not turning on**
- Tap the screen to wake the device
- Check battery charge level

**Time not syncing**
- Verify WiFi credentials in `config.h`
- Check WiFi network availability
- Monitor serial output for error messages

**Incorrect time zone**
- Adjust `GMT_OFFSET_SEC` in `config.h`
- Example: UTC-5 = -18000, UTC+1 = 3600

**No vibration reminders**
- Ensure current time is between 9:00 AM and 5:30 PM
- Check motor pin connection (GPIO04)

## Development

Serial debugging is available at 115200 baud. Connect via USB to view:
- Wake-up reasons
- NTP sync status
- Touch events
- Display state changes

## License

This project is open source. Feel free to modify and distribute.

## Credits

Built for LILYGO T-Watch using the LilyGo Watch Library and LVGL graphics library.
