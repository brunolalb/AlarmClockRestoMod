#include <Arduino.h>
#include <rom/rtc.h>

#include <HardwareConfig.h>
#include <SoftwareConfig.h>

#include <AlarmController.h>
#include <ButtonReader.h>
#include <ClockController.h>
#include <DisplayManager.h>
#include <GeneralConfigController.h>
#include <OnboardLedController.h>
#include <CLIController.h>
#include <SdController.h>
#include <SoundController.h>
#include <WiFiController.h>
#include <WebServerController.h>

#include <Coordinator.h>

//#define ONBOARDLED_OFF
//#define DISPLAY_OFF
//#define SDCARD_OFF
//#define SOUND_OFF
//#define WIRELESS_OFF
//#define WEBSERVER_OFF
//#define BUTTONS_OFF
//#define ALARMS_OFF
//#define CLOCK_OFF
//#define GENERALCONFIG_OFF
//#define CLI_OFF

typedef struct modules_ {
  OnboardLedController *led;
  DisplayManager *display;
  SdController *sd_card;
  SoundController *sound;
  WiFiController *wifi;
  WebServerController *webserver;
  ButtonReader *buttons;
  AlarmController *alarm;
  ClockController *clock;
  GeneralConfigController *config;
  CLIController *cli;
  Coordinator *coordinator;
} Modules;

Modules modules;

void create_modules() {
  memset(&modules, 0, sizeof(Modules));

#ifndef ONBOARDLED_OFF
  modules.led = new OnboardLedController(ONBOARD_LED_PIN, 500);
#endif

#ifndef SDCARD_OFF
  modules.sd_card = new SdController( SD_SPI_CS_PIN,
                                      SD_SPI_SCK_PIN,
                                      SD_SPI_MISO_PIN,
                                      SD_SPI_MOSI_PIN,
                                      SD_SPI_FREQUENCY_HZ);
#endif

#ifndef DISPLAY_OFF
  modules.display = new DisplayManager( DISPLAY_CLK_PIN,
                                        DISPLAY_DIO_PIN,
                                        DISPLAY_SEPARATOR_MODE_DEFAULT);
#endif

#ifndef CLOCK_OFF
  modules.clock = new ClockController(RTC_SQW_PIN,
                                      RTC_I2C_SDA_PIN,
                                      RTC_I2C_SCL_PIN,
                                      RTC_I2C_FREQUENCY_HZ);
#endif

#ifndef ALARMS_OFF
  modules.alarm = new AlarmController(modules.sd_card);
#endif

#ifndef SOUND_OFF
  SoundController::HardwareConfig hwConfig = {
    .i2sBclkPin = I2S_BCLK_PIN,
    .i2sLrclkPin = I2S_LRCLK_PIN,
    .i2sDataPin = I2S_DATA_PIN,
    .SDPin = AUDIO_SD,
    .GAINMuxS1Pin = AUDIO_GAIN_MUX_S1,
    .GAINMuxS2Pin = AUDIO_GAIN_MUX_S2,
    .GAINMuxS3Pin = AUDIO_GAIN_MUX_S3,
    .volumePotentiometerPin = AUDIO_VOLUME_POT
  };
  modules.sound = new SoundController(modules.sd_card,
                                      &hwConfig);
#endif

#ifndef GENERALCONFIG_OFF
  modules.config = new GeneralConfigController(modules.sd_card);
#endif

#ifndef WEBSERVER_OFF
  modules.webserver = new WebServerController(modules.alarm,
                                              modules.clock,
                                              modules.sd_card,
                                              modules.sound,
                                              modules.display,
                                              modules.config);
#endif

#ifndef WIRELESS_OFF
  modules.wifi = new WiFiController();
#endif

#ifndef BUTTONS_OFF
  ButtonReader::HardwareConfig ButtonsHWConfig = {
    .i2cSdaPin = RADIO_BUTTONS_I2C_SDA_PIN,
    .i2cSclPin = RADIO_BUTTONS_I2C_SCL_PIN,
    .i2cFrequencyHz = RADIO_BUTTONS_I2C_FREQUENCY_HZ,
    .i2cAddress = RADIO_BUTTONS_I2C_ADDRESS
  };
  ButtonReader::ButtonsChannels buttonsChannels = {
    .RADIO_OFF = RADIO_BUTTON_OFF_CHANNEL,
    .RADIO_ON = RADIO_BUTTON_ON_CHANNEL,
    .RADIO_AUTOM = RADIO_BUTTON_AUTOM_CHANNEL,
    .RADIO_ALARM = RADIO_BUTTON_ALARM_CHANNEL,
    .RADIO_MW = RADIO_BUTTON_MW_CHANNEL,
    .RADIO_FM = RADIO_BUTTON_FM_CHANNEL,
    .RADIO_AFC = RADIO_BUTTON_AFC_CHANNEL,
    .DISPLAY_SLOW = DISPLAY_BUTTON_SLOW_CHANNEL,
    .DISPLAY_FAST = DISPLAY_BUTTON_FAST_CHANNEL,
    .DISPLAY_SLEEP_TOP = DISPLAY_BUTTON_SLEEP_TOP_CHANNEL,
    .DISPLAY_SIGNAL = DISPLAY_BUTTON_SIGNAL_CHANNEL,
    .DISPLAY_TIME = DISPLAY_BUTTON_TIME_CHANNEL,
    .DISPLAY_SLEEP_FRONT = DISPLAY_BUTTON_SLEEP_FRONT_CHANNEL,
    .DISPLAY_ILLUM = DISPLAY_BUTTON_ILLUM_CHANNEL
  };
  modules.buttons = new ButtonReader(&ButtonsHWConfig,
                                     &buttonsChannels);
#endif

#ifndef CLI_OFF
  modules.cli = new CLIController(modules.clock,
                                  modules.sd_card,
                                  modules.alarm,
                                  modules.webserver,
                                  modules.buttons);
#endif

#ifndef COORDINATOR_OFF
  modules.coordinator = new Coordinator(modules.display,
                                        modules.clock,
                                        modules.config,
                                        modules.webserver,
                                        modules.alarm,
                                        modules.buttons,
                                        modules.sound);
#endif
}


void initialize_modules() {
  if (modules.led) if (!modules.led->initialize()) {
    Serial.println("main: onboard LED initialization failed");
  }

  if (modules.sd_card) if (!modules.sd_card->initialize()) {
    Serial.println("main: SD Card initialization failed");
  }

  GeneralConfigController::ConfigData configData = {
    .hostname = WIFI_DEFAULT_HOSTNAME,
    .timezonePosix = RTC_TIMEZONE_POSIX_DEFAULT,
    .timeOffsetMinutes = RTC_TIME_OFFSET_MINUTES_DEFAULT,
    .brightness = DISPLAY_BRIGHTNESS_DEFAULT,
    .ftpUsername = DEFAULT_FTP_USERNAME,
    .ftpPassword = DEFAULT_FTP_PASSWORD
  };
  if (modules.config) if (!modules.config->initialize(&configData, modules.coordinator)) {
    Serial.println("main: general configuration initialization failed");
  }

  if (modules.display) if (!modules.display->initialize(modules.config ? modules.config->brightness() : DISPLAY_BRIGHTNESS_DEFAULT)) {
    Serial.println("main: display initialization failed");
  }

  WiFiController::WifiConfig wifiConfig = {
    .hostname = modules.config ? modules.config->hostname() : WIFI_DEFAULT_HOSTNAME,
    .config_portal_timeout_sec = WIFI_CONFIG_PORTAL_TIMEOUT_S
  };
  if (modules.wifi) { 
    if (!modules.wifi->initialize(&wifiConfig)) {
      Serial.println("main: WiFi initialization failed");
    }
  } else {
    WiFi.mode(WIFI_OFF);
  }

  if (modules.buttons) if (!modules.buttons->initialize(modules.display ? modules.display->display() : nullptr,
                                                        modules.coordinator)) {
    Serial.println("main: button reader initialization failed");
  }

  ClockController::TimeConfig clockConfig = {
    .ntpServer = RTC_NTP_SERVER,
    .timezonePosix = modules.config ? modules.config->timezonePosix() : RTC_TIMEZONE_POSIX_DEFAULT,
    .timeOffsetMinutes = modules.config ? modules.config->timeOffsetMinutes() : RTC_TIME_OFFSET_MINUTES_DEFAULT,
    .daylightOffsetSeconds = RTC_NTP_DAYLIGHT_OFFSET_SECONDS,
    .ntpSyncIntervalMs = RTC_NTP_SYNC_INTERVAL_MS
  };
  if (modules.clock) if (!modules.clock->initialize(&clockConfig, modules.coordinator)) {
    Serial.println("main: clock initialization failed");
  }

  if (modules.alarm) if (!modules.alarm->initialize(modules.coordinator)) {
    Serial.println("main: alarm initialization failed");
  }

  if (modules.sound) if (!modules.sound->initialize()) {
    Serial.println("main: sound initialization failed");
  }

  WebServerController::WebserverConfig webserverCfg = {
    .port = DEFAULT_WEB_SERVER_PORT,
    .ftpUsername = modules.config ? modules.config->ftpUsername() : DEFAULT_FTP_USERNAME,
    .ftpPassword = modules.config ? modules.config->ftpPassword() : DEFAULT_FTP_PASSWORD
  };
  if (modules.webserver) if (!modules.webserver->initialize(&webserverCfg)) {
    Serial.println("main: web server initialization failed");
  }

  if (modules.cli) if (!modules.cli->initialize()) {
    Serial.println("main: CLI initialization failed");
  }

  if (modules.coordinator) if (!modules.coordinator->begin()) {
    Serial.println("main: coordinator initialization failed");
  }
}


void setup() {
  esp_log_level_set("*", ESP_LOG_VERBOSE);

  Serial.begin(115200);

  vTaskDelay(pdMS_TO_TICKS(1000));

  Serial.printf("\n\n\n");
  Serial.println("*********************");
  Serial.println("***  RadioWecker  ***");
  Serial.println("*********************");
  esp_reset_reason_t r = esp_reset_reason();
  Serial.printf("Reset reason %i\n", r);
  Serial.printf("CPU0 reset reason %i\n", rtc_get_reset_reason(0));
  Serial.printf("CPU1 reset reason %i\n", rtc_get_reset_reason(1));
  Serial.printf("\n\n\n");

  create_modules();

  initialize_modules();

  delay(1000);

  modules.coordinator->postEvent({Coordinator::EventType::StartupDone, 0});
}


void loop() {
  vTaskDelay(pdMS_TO_TICKS(100));
}
