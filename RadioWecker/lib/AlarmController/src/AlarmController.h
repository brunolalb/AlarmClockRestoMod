#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include <FreeRTOS.h>
#include <freertos/timers.h>
#include <freertos/queue.h>

#include <SdController.h>
#include <SoundController.h>
#include <Coordinator.h>

class AlarmController {
 public:
  enum class Message : uint8_t { None, Alarm, Sleep, Stop };
  struct AlarmSettings {
    bool enabled;
    bool enabled_days[7]; // 0=Monday
    uint8_t time_hour;
    uint8_t time_min;
    uint8_t snooze_min;
    SoundController::SoundSource soundSource;
    String soundPath;
    uint32_t soundStartAt;
    uint16_t soundVolume;
  };

  explicit AlarmController(SdController* sdController);

  bool initialize(Coordinator* coordinator);
  BaseType_t sendMessage(Message message);

  // Webserver related
  JsonDocument handleGetAlarmConfig();
  JsonDocument handleSaveAlarmConfig(JsonDocument doc);

  // general API
  uint8_t alarmCount() const;
  void getAlarmInfo(AlarmSettings* alarm_settings) const;
  void getDefaultAlarm(String* defaultAlarmPath, SoundController::SoundSource* defaultSource) const;

 private:
  static constexpr uint8_t MAX_ALARMS = 10;
  static const char* ALARM_FILE;
  const String DEFAULT_ALARM_PATH = "/alarms/bemtevi.mp3";
  const SoundController::SoundSource DEFAULT_ALARM_SOURCE = SoundController::SoundSource::Internal;

  static void monitorTaskEntry(void *arg);
  void monitorTask();
  void updateAlarmSettings(const AlarmSettings* settings, uint8_t count);
  bool isValidSettings(const AlarmSettings& settings) const;
  bool compareAlarmSettings(const AlarmSettings* settings1, uint8_t count1, const AlarmSettings* settings2, uint8_t count2) const;
  AlarmSettings getNextAlarm() const;
  uint32_t timeUntilAlarm_ms(const AlarmSettings& alarm) const;
  /*********************************/
  /********* File Handling *********/
  /*********************************/
  /******* LittleFS ********/
  bool LittleFS_ensureInit();
  bool LittleFS_read(AlarmSettings* settings, uint8_t& count);
  bool LittleFS_save(const AlarmSettings* settings, uint8_t count);
  /******* SD Card ********/
  bool SDCard_read(AlarmSettings* settings, uint8_t& count);
  bool SDCard_save(const AlarmSettings* settings, uint8_t count);
  /******* Generic ********/
  bool loadAlarmSettings(const AlarmSettings* settings, uint8_t count);
  bool saveAlarmSettings(const AlarmSettings* settings, uint8_t count);
  bool parseAlarmSettingsDocument(File file, AlarmSettings* settings, uint8_t& count) const;
  /*********************************/
  /********* JSON *********/
  /*********************************/
  bool parseJSON(JsonVariantConst alarmVariant, AlarmSettings& outSettings) const;
  JsonDocument makeJSON(const AlarmSettings* settings, uint8_t count);
  void appendToJSON(const AlarmSettings& settings, JsonArray& alarms) const;
  bool saveJSON(const AlarmSettings* settings, uint8_t count, File file);

  /*********************************/
  /********* Alarms *********/
  /*********************************/
  static void onNextAlarmTimer(TimerHandle_t xTimer);


  SdController* sdController_;
  Coordinator* coordinator_ = nullptr;

  TaskHandle_t _monitorTask = nullptr;

  QueueHandle_t messageQueue_ = nullptr; // queue for messages
  static AlarmController* activeInstance_; // for the static callback functions to access the active instance
  TimerHandle_t nextAlarmTimer_ = nullptr; // timer for scheduling the next alarm

  AlarmSettings alarmSettings_[MAX_ALARMS];
  uint8_t alarmCount_ = 0;
  AlarmSettings currentAlarm_;
};
