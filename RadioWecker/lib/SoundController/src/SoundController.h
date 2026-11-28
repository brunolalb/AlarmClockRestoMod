#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include <Audio.h>
#include <SdController.h>
#include <FS.h>

#include <FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

class WebServer;

class SoundController {
 public:
  enum class WebServerCommand {
    GetStatus,
    Play,
    PlayRadio,
    PauseToggle,
    Stop,
    Next,
    Previous,
    SetVolume,
  };
  struct HardwareConfig {
    uint8_t i2sBclkPin;
    uint8_t i2sLrclkPin;
    uint8_t i2sDataPin;
    uint8_t SDPin;
    uint8_t GAINMuxS1Pin;
    uint8_t GAINMuxS2Pin;
    uint8_t GAINMuxS3Pin;
    uint8_t volumePotentiometerPin;
  };
  enum class SoundSource : uint8_t { None, SD, Internal, URL };
  struct CurrentAudio {
    String path;
    SoundSource source;
    fs::FS* fs;
    uint32_t offset;
    uint8_t volume_percent;
  };

  SoundController(SdController* sdController,
                  const HardwareConfig *hwConfig);

  static constexpr size_t kSupportedFileExtensionCount = 3;
  static constexpr const char* kSupportedFileExtensions[kSupportedFileExtensionCount] = {".mp3", ".wav", ".ogg"};
  static constexpr const char* kStandardAlarmsDir = "/alarms";
  static constexpr size_t kMaxListedFiles = 300;
  static constexpr uint8_t kMaxListDepth = 6;

  static constexpr const char* DEFAULT_EFFECTS_SUCCESS = "/effects/success.wav";
  static constexpr SoundSource DEFAULT_EFFECTS_SOURCE = SoundSource::Internal;
  static constexpr const int8_t DEFAULT_EFFECTS_VOLUME = 80;

  bool initialize();
  bool startAudio(const SoundSource source, const String path, String error, int8_t volume = -1, const uint32_t offset = 0);
  bool stopAudio();

  /// old
  void handleWebServerCommand(WebServer& webServer, WebServerCommand command);
  // Lists a single folder of the standard alarms (LittleFS). folderPath must be inside kStandardAlarmsDir;
  // an empty folderPath lists the root of kStandardAlarmsDir.
  JsonDocument handleGetDefaultAlarms(const String& folderPath);

  bool isReady() const { return ready_; }
  bool isPlaying() const;
  const String& currentTrack() const;
  uint8_t volume() const;

 private:
  enum class Message : uint8_t { Start, Stop, Pause, Volume };
  
  SdController* sdController_;
  Audio audio_;
  HardwareConfig hwConfig_;
  
  QueueHandle_t messageQueue_ = nullptr; // queue for messages
  TaskHandle_t _updateTask;
  TaskHandle_t _volumeTask;

  uint8_t volume_ = 0;
  bool volumeLocked_ = false;
  bool ready_ = false;
  bool playing_ = false;
  bool paused_ = false;
  CurrentAudio currentAudio_;
  uint32_t updateIntervalMs_ = 100; // Default update interval in milliseconds


  static void updateTaskEntry(void *arg);
  void updateTask();
  static void volumeTaskEntry(void *arg);
  void volumeTask();

  bool setVolume(const uint8_t volume, const bool lock = false);
  bool startTrack(const SoundSource source, const String path, const uint32_t offset, String error);
  
  /// old

  String normalizePath(const String& requestedPath) const;
  String normalizeRadioUrl(const String& requestedUrl) const;
  bool resolveLocalPlaybackPath(const String& path, String& playbackPath) const;
  bool startLocalTrack(const String& playbackPath, String& error);
  bool findNextMusicFile(String& nextTrack) const;
  bool findPreviousMusicFile(String& prevTrack) const;
  void clearTrackMetadata();
  void populateTrackMetadataFromFile(const String& playbackPath);


  String trackTitle_;
  String trackArtist_;
  String trackAlbum_;
  String trackYear_;
  String trackFormat_;
  String trackFolder_;
};
