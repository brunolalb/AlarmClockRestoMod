#include "SoundController.h"

#include <ArduinoJson.h>
#include <HardwareConfig.h>
#include <WiFi.h>
#include <WebServer.h>

#include <FsUtils.h>

#include <LittleFS.h>

#define SOUND_UPDATETASK_QUEUE_LENGTH     16

#define SOUND_UPDATETASK_STACKSIZE_BYTES  30 * 1024
#define SOUND_UPDATETASK_PRIORITY         configMAX_PRIORITIES - 1

#define SOUND_VOLUMETASK_STACKSIZE_BYTES  5 * 1024
#define SOUND_VOLUMETASK_PRIORITY         configMAX_PRIORITIES - 1

// Out-of-line definition required for ODR-use before C++17
constexpr const char* SoundController::kSupportedFileExtensions[];

namespace {
void warmUpAudioDecoder(Audio& audio) {
  for (uint8_t i = 0; i < 24; ++i) {
    audio.loop();
    delay(1);
  }
}

String trimTagText(const char* buffer, size_t len) {
  if (buffer == nullptr || len == 0) {
    return String();
  }

  size_t start = 0;
  while (start < len && (buffer[start] == ' ' || buffer[start] == '\0')) {
    ++start;
  }

  if (start >= len) {
    return String();
  }

  size_t end = len;
  while (end > start) {
    const char c = buffer[end - 1];
    if (c == ' ' || c == '\0') {
      --end;
      continue;
    }
    break;
  }

  if (end <= start) {
    return String();
  }

  String out;
  out.reserve(end - start);
  for (size_t i = start; i < end; ++i) {
    out += buffer[i];
  }
  return out;
}

String upperExtensionFromPath(const String& path) {
  const int dotIdx = path.lastIndexOf('.');
  if (dotIdx < 0 || dotIdx + 1 >= static_cast<int>(path.length())) {
    return String("Unknown");
  }

  String ext = path.substring(dotIdx + 1);
  ext.toUpperCase();
  return ext;
}

String folderFromPath(const String& path) {
  const int slashIdx = path.lastIndexOf('/');
  if (slashIdx <= 0) {
    return String("/");
  }
  return path.substring(0, slashIdx);
}

String titleFromPath(const String& path) {
  int slashIdx = path.lastIndexOf('/');
  if (slashIdx < 0) {
    slashIdx = -1;
  }

  const int dotIdx = path.lastIndexOf('.');
  const int endIdx = dotIdx > slashIdx ? dotIdx : static_cast<int>(path.length());
  if (endIdx <= slashIdx + 1) {
    return String();
  }
  return path.substring(slashIdx + 1, endIdx);
}
}

//void audio_info(const char *info){
//    Serial.print("info        "); Serial.println(info);
//}

SoundController::SoundController( SdController* sdController,
                                  const HardwareConfig *hwConfig)
    : sdController_(sdController),
      audio_(),
      hwConfig_(*hwConfig) {}

bool SoundController::initialize() {
  // start ShutDown pin
  //AUDIO_SHUTDOWN_MODE_OFF();
  AUDIO_SHUTDOWN_MODE_ON();

  // no need to start ADC for potentiometer anymore

  // start MUX at lowest gain
  pinMode(hwConfig_.GAINMuxS1Pin, OUTPUT);
  pinMode(hwConfig_.GAINMuxS2Pin, OUTPUT);
  pinMode(hwConfig_.GAINMuxS3Pin, OUTPUT);
  // digitalWrite(hwConfig_.GAINMuxS1Pin, AUDIO_GAIN_3DB & 0b001);
  // digitalWrite(hwConfig_.GAINMuxS2Pin, (AUDIO_GAIN_3DB & 0b010) >> 1);
  // digitalWrite(hwConfig_.GAINMuxS3Pin, (AUDIO_GAIN_3DB & 0b100) >> 2);
  
  digitalWrite(hwConfig_.GAINMuxS1Pin, AUDIO_GAIN_9DB & 0b001);
  digitalWrite(hwConfig_.GAINMuxS2Pin, (AUDIO_GAIN_9DB & 0b010) >> 1);
  digitalWrite(hwConfig_.GAINMuxS3Pin, (AUDIO_GAIN_9DB & 0b100) >> 2);

  //start MAX98357A
  bool max98357_ok = audio_.setPinout(hwConfig_.i2sBclkPin, hwConfig_.i2sLrclkPin, hwConfig_.i2sDataPin);
  if (!max98357_ok) {
    Serial.println("sound: MAX98357A init failed");
    return false;
  }
  audio_.setVolume(volume_);

  messageQueue_ = xQueueCreate(SOUND_UPDATETASK_QUEUE_LENGTH, sizeof(Message));
  if (!messageQueue_) {
    Serial.println("sound: failed to create message queue");
    return false;
  }

  if (xTaskCreate(updateTaskEntry, 
                  "SoundUpdate", 
                  SOUND_UPDATETASK_STACKSIZE_BYTES, 
                  this, 
                  SOUND_UPDATETASK_PRIORITY, 
                  &_updateTask) != pdPASS) {
    Serial.println("sound: failed to create update task");
    return false;
  }

  if (xTaskCreate(volumeTaskEntry, 
                  "SoundVolume", 
                  SOUND_VOLUMETASK_STACKSIZE_BYTES, 
                  this, 
                  SOUND_VOLUMETASK_PRIORITY, 
                  &_volumeTask) != pdPASS) {
    Serial.println("sound: failed to create volume task");
    return false;
  }


  Serial.println("sound: initialized");
  ready_ = true;

  return max98357_ok;
}

void SoundController::volumeTaskEntry(void *arg) {
  static_cast<SoundController *>(arg)->volumeTask();
}

void SoundController::volumeTask() {
  uint16_t volumeReading = 0;
  uint8_t volume = 0;
  uint8_t lastVolume = 0;
  
  vTaskDelay(pdMS_TO_TICKS(1000)); // initial delay for the volume task to stabilize

  // Vol - Pot
  //  0 - 0
  //  1 - 5
  //  2 - 180
  //  3 - 360
  //  4 - 500
  //  5 - 560
  //  6 - 690
  //  7 - 1700
  //  8 - 2600
  //  9 - 3900
  // 10 - 4095

  while (1) {
    volumeReading = analogRead(hwConfig_.volumePotentiometerPin);
    volume = map(volumeReading, 0, 4095, 0, 100);

    if (volume != lastVolume) {
      lastVolume = volume;
      //setVolume(volume);
      //Serial.println("sound: volume " + String(volume));
    }
    //Serial.println("sound: volume pot " + String(volumeReading));
    if (playing_) {
      vTaskDelay(pdMS_TO_TICKS(100));
    } else {
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }
}

void SoundController::updateTaskEntry(void *arg) {
  static_cast<SoundController *>(arg)->updateTask();
}

void SoundController::updateTask() {
  Message msg;
  BaseType_t result;

  vTaskDelay(pdMS_TO_TICKS(1000));

  while (1) {
    // check for messages in the queue
    result = xQueueReceive(messageQueue_, &msg, 0);
    if (result == pdTRUE) {
      Serial.println("sound: task: received message: " + String(static_cast<uint8_t>(msg)));
      switch (msg) {
        case Message::Start: {
          // handle start message
          stopAudio();

          if (currentAudio_.source != SoundSource::URL) {
            bool ret;
            if (currentAudio_.offset < 0) {
              // random offset
              // to get the total duration of the audio file, we need to play it for a short while
              // * set the volume to 0, 
              // * let it play for a second, 
              // * get the total duration, calculate the offset
              // * set the offset and restore original volume
              uint32_t totalDuration;
              uint8_t volume = audio_.getVolume();
              audio_.setVolume(0);
              ret = audio_.connecttoFS(*currentAudio_.fs, currentAudio_.path.c_str());
              for (uint8_t i = 0; i < 20; i++) {
                audio_.loop();
                vTaskDelay(pdMS_TO_TICKS(50));
              }
              totalDuration = audio_.getAudioFileDuration();
              totalDuration -= totalDuration / 20; // 20% of margin to avoid reaching the end too soon
              currentAudio_.offset = random(0, totalDuration);
              audio_.setTimeOffset(currentAudio_.offset);
              audio_.setVolume(volume);
              Serial.println("sound: task: random offset: " + String(currentAudio_.offset) + "(total: " + String(totalDuration) + ")");
            } else {
              ret = audio_.connecttoFS(*currentAudio_.fs, currentAudio_.path.c_str(), currentAudio_.offset);
            }
            if (!ret) {
              Serial.println("sound: task: failed to start fs audio");
              break;
            } 
          } else {
            if (!audio_.connecttohost(currentAudio_.path.c_str())) {
              Serial.println("sound: task: failed to start url");
              break;
            }
          }

          playing_ = true;
          paused_ = false;
          break;
        }
        case Message::Stop:
          stopAudio();
          break;
        case Message::Pause:
          paused_ = !paused_;
          break;
        case Message::Volume: {
          bool ok = setVolume(currentAudio_.volume_percent, true);
          if (!ok) {
            Serial.println("sound: failed to set volume");
          }
          break;
        }
      }
    }

    audio_.loop();
    playing_ = audio_.isRunning();
    if (!playing_) {
      paused_ = false;
      updateIntervalMs_ = 100;
    }

    vTaskDelay(pdMS_TO_TICKS(updateIntervalMs_));
  }
}

/// API

bool SoundController::startAudio(const SoundSource source, const String path, String error, int8_t volume, const int32_t offset) {
  Serial.println("sound: startAudio: " + path + "(" + String(static_cast<uint8_t>(source)) + ")" + " volume: " + String(volume) + "\% offset: " + String(offset) + "s");
  
  bool ok = startTrack(source, path, offset, error);
  if (!ok) {
    Serial.println("sound: failed to start track: " + error);
    return false;
  }

  if (volume >= 0) {
    if (volume > 100) volume = 100;
    currentAudio_.volume_percent = volume;
    Message msg = Message::Volume;
    BaseType_t error = xQueueSend(messageQueue_, &msg, 0);
    if (error != pdTRUE) {
      Serial.println("sound: failed to send volume message");
      return false;
    }
  }

  return true;
}

bool SoundController::stopAudio() {
  if (!playing_) {
    return false;
  }
  Serial.println("sound: stopAudio");
  audio_.stopSong();
  playing_ = false;
  paused_ = false;

  volumeLocked_ = false; // Unlock volume when stopping audio

  return true;
}

/// Internal API

bool SoundController::setVolume(const uint8_t volume, const bool lock) {
  uint8_t volume_translated = (uint8_t)map(volume, 0, 100, 0, 21);
  if (volumeLocked_) {
    return false;
  }
  volume_ = volume;
  // todo: use gains
  Serial.println("sound: setVolume: " + String(volume_translated) + "/21");
  audio_.setVolume(volume_translated);
  volumeLocked_ = lock;
  return true;
}

bool SoundController::startTrack(const SoundSource source, const String path, const int32_t offset, String error) {
  if (!ready_) {
    Serial.println("sound: startTrack: not ready");
    error = "sound not started";
    return false;
  }
  Serial.println("sound: startTrack: " + path + " (" + String(static_cast<uint8_t>(source)) + ")" + " offset: " + String(offset));

  if (source == SoundSource::SD) {
    if (!sdController_ || !sdController_->isReady()) {
      error = "SD controller not ready";
      return false;
    }
    currentAudio_.path = path;
    currentAudio_.source = source;
    currentAudio_.fs = &sdController_->fs();
    currentAudio_.offset = offset;
  } else if (source == SoundSource::Internal) {
    LittleFS.begin();
    currentAudio_.path = path;
    currentAudio_.source = source;
    currentAudio_.fs = &LittleFS;
    currentAudio_.offset = offset;
  } else if (source == SoundSource::URL) {
    currentAudio_.path = path;
    currentAudio_.source = source;
    currentAudio_.fs = nullptr; //doesnt matter
    currentAudio_.offset = 0; // doesn't matter
  }
  
  Message msg = Message::Start;
  xQueueSend(messageQueue_, &msg, 0);

  updateIntervalMs_ = 1;

  return true;
}

/// old

bool SoundController::isPlaying() const {
  return playing_;
}

const String& SoundController::currentTrack() const {
  return currentAudio_.path;
}

uint8_t SoundController::volume() const {
  return volume_;
}

String SoundController::normalizePath(const String& requestedPath) const {
  String path = requestedPath;
  path.trim();
  if (path.length() == 0) {
    return String();
  }

  if (path.indexOf("..") >= 0) {
    return String();
  }

  if (!path.startsWith("/")) {
    path = "/" + path;
  }

  return path;
}

String SoundController::normalizeRadioUrl(const String& requestedUrl) const {
  String url = requestedUrl;
  url.trim();
  if (url.length() == 0) {
    return String();
  }

  if (!(url.startsWith("http://") || url.startsWith("https://"))) {
    return String();
  }

  return url;
}

bool SoundController::resolveLocalPlaybackPath(const String& path, String& playbackPath) const {
  if (!sdController_ || !sdController_->isReady()) {
    return false;
  }

  playbackPath = path;
  if (sdController_->exists(playbackPath)) {
    return true;
  }

  if (playbackPath.startsWith("/")) {
    const String noSlashPath = playbackPath.substring(1);
    if (sdController_->exists(noSlashPath)) {
      playbackPath = noSlashPath;
      return true;
    }
  }

  return false;
}

bool SoundController::startLocalTrack(const String& playbackPath, String& error) {
  if (!ready_) {
    error = "Audio init failed";
    return false;
  }

  audio_.stopSong();
  if (!audio_.connecttoFS(sdController_->fs(), playbackPath.c_str())) {
    error = "Playback start failed";
    return false;
  }

  warmUpAudioDecoder(audio_);

  currentAudio_.path = playbackPath;
  populateTrackMetadataFromFile(playbackPath);
  playing_ = true;
  paused_ = false;
  return true;
}

void SoundController::clearTrackMetadata() {
  trackTitle_ = "";
  trackArtist_ = "";
  trackAlbum_ = "";
  trackYear_ = "";
  trackFormat_ = "";
  trackFolder_ = "";
}

void SoundController::populateTrackMetadataFromFile(const String& playbackPath) {
  clearTrackMetadata();

  String normalizedPath = playbackPath;
  if (!normalizedPath.startsWith("/")) {
    normalizedPath = "/" + normalizedPath;
  }

  trackTitle_ = titleFromPath(normalizedPath);
  trackFormat_ = upperExtensionFromPath(normalizedPath);
  trackFolder_ = folderFromPath(normalizedPath);

  File trackFile = sdController_->open(normalizedPath, FILE_READ);
  if (!trackFile) {
    trackFile = sdController_->open(playbackPath, FILE_READ);
  }

  if (!trackFile) {
    return;
  }

  const size_t size = static_cast<size_t>(trackFile.size());
  if (size >= 128) {
    if (trackFile.seek(size - 128)) {
      char tag[128];
      const size_t readCount = trackFile.read(reinterpret_cast<uint8_t*>(tag), sizeof(tag));
      if (readCount == sizeof(tag) && tag[0] == 'T' && tag[1] == 'A' && tag[2] == 'G') {
        const String id3Title = trimTagText(&tag[3], 30);
        const String id3Artist = trimTagText(&tag[33], 30);
        const String id3Album = trimTagText(&tag[63], 30);
        const String id3Year = trimTagText(&tag[93], 4);

        if (id3Title.length() > 0) {
          trackTitle_ = id3Title;
        }
        trackArtist_ = id3Artist;
        trackAlbum_ = id3Album;
        trackYear_ = id3Year;
      }
    }
  }

  trackFile.close();
}

bool SoundController::findNextMusicFile(String& nextTrack) const {
  nextTrack = String();
  if (!sdController_ || !sdController_->isReady()) {
    return false;
  }

  const String currentNoSlash = currentAudio_.path.startsWith("/") ? currentAudio_.path.substring(1) : currentAudio_.path;
  const String currentWithSlash = currentAudio_.path.startsWith("/") ? currentAudio_.path : ("/" + currentAudio_.path);

  File root = sdController_->open("/", FILE_READ);
  if (!root || !root.isDirectory()) {
    return false;
  }

  String firstTrack;
  bool foundCurrent = false;

  File file = root.openNextFile();
  while (file) {
    if (!file.isDirectory()) {
      const String name = String(file.name());
      if (FsUtils::filterFilename(name, kSupportedFileExtensions, kSupportedFileExtensionCount)) {
        if (firstTrack.length() == 0) {
          firstTrack = name;
        }

        if (foundCurrent) {
          nextTrack = name;
          file.close();
          root.close();
          return true;
        }

        if (name == currentAudio_.path || name == currentNoSlash || name == currentWithSlash) {
          foundCurrent = true;
        }
      }
    }
    file.close();
    file = root.openNextFile();
  }

  root.close();

  if (firstTrack.length() > 0) {
    nextTrack = firstTrack;
    return true;
  }

  return false;
}

bool SoundController::findPreviousMusicFile(String& prevTrack) const {
  prevTrack = String();
  if (!sdController_ || !sdController_->isReady()) {
    return false;
  }

  const String currentNoSlash = currentAudio_.path.startsWith("/") ? currentAudio_.path.substring(1) : currentAudio_.path;
  const String currentWithSlash = currentAudio_.path.startsWith("/") ? currentAudio_.path : ("/" + currentAudio_.path);

  File root = sdController_->open("/", FILE_READ);
  if (!root || !root.isDirectory()) {
    return false;
  }

  String lastTrack;
  bool foundCurrent = false;

  File file = root.openNextFile();
  while (file) {
    if (!file.isDirectory()) {
      const String name = String(file.name());
      if (FsUtils::filterFilename(name, kSupportedFileExtensions, kSupportedFileExtensionCount)) {
        if (name == currentAudio_.path || name == currentNoSlash || name == currentWithSlash) {
          foundCurrent = true;
          if (lastTrack.length() > 0) {
            prevTrack = lastTrack;
            file.close();
            root.close();
            return true;
          }
          break;
        }
        lastTrack = name;
      }
    }
    file.close();
    file = root.openNextFile();
  }

  root.close();

  if (foundCurrent && lastTrack.length() > 0) {
    prevTrack = lastTrack;
    return true;
  }

  if (lastTrack.length() > 0) {
    prevTrack = lastTrack;
    return true;
  }

  return false;
}

void SoundController::handleWebServerCommand(WebServer& webServer, WebServerCommand command) {
  if (command != WebServerCommand::GetStatus && webServer.method() != HTTP_POST) {
    webServer.send(405, "application/json", "{\"ok\":false,\"error\":\"Method not allowed\"}");
    return;
  }

  switch (command) {
    case WebServerCommand::GetStatus: {
      StaticJsonDocument<768> doc;
      doc["ready"] = isReady();
      doc["playing"] = isPlaying();
      doc["paused"] = paused_;
      doc["track"] = currentAudio_.path;
      doc["trackTitle"] = trackTitle_;
      doc["trackArtist"] = trackArtist_;
      doc["trackAlbum"] = trackAlbum_;
      doc["trackYear"] = trackYear_;
      doc["trackFormat"] = trackFormat_;
      doc["trackFolder"] = trackFolder_;
      doc["volume"] = volume_;

      if (isReady()) {
        const uint32_t positionSec = audio_.getAudioCurrentTime();
        const uint32_t durationSec = audio_.getAudioFileDuration();
        doc["positionSec"] = positionSec;
        doc["durationSec"] = durationSec;
        doc["progressPct"] = durationSec > 0
                                 ? (100.0 * static_cast<double>(positionSec) / static_cast<double>(durationSec))
                                 : 0.0;
      } else {
        doc["positionSec"] = 0;
        doc["durationSec"] = 0;
        doc["progressPct"] = 0.0;
      }

      String payload;
      serializeJson(doc, payload);
      webServer.send(200, "application/json", payload);
      return;
    }

    case WebServerCommand::Play: {
      if (!webServer.hasArg("plain")) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing JSON body\"}");
        return;
      }

      StaticJsonDocument<256> doc;
      const DeserializationError err = deserializeJson(doc, webServer.arg("plain"));
      if (err) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
        return;
      }

      const String requestedPath = doc["path"] | "";
      const String path = normalizePath(requestedPath);
      if (path.length() == 0 || !FsUtils::filterFilename(path, kSupportedFileExtensions, kSupportedFileExtensionCount)) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid music path\"}");
        return;
      }

      if (!sdController_ || !sdController_->isReady()) {
        webServer.send(503, "application/json", "{\"ok\":false,\"error\":\"SD not ready\"}");
        return;
      }

      String playbackPath;
      if (!resolveLocalPlaybackPath(path, playbackPath)) {
        webServer.send(404, "application/json", "{\"ok\":false,\"error\":\"File not found\"}");
        return;
      }

      String error;
      if (!startLocalTrack(playbackPath, error)) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + error + "\"}");
        return;
      }

      StaticJsonDocument<192> response;
      response["ok"] = true;
      response["track"] = currentAudio_.path;
      String payload;
      serializeJson(response, payload);
      webServer.send(200, "application/json", payload);
      return;
    }

    case WebServerCommand::PlayRadio: {
      if (!webServer.hasArg("plain")) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing JSON body\"}");
        return;
      }

      StaticJsonDocument<256> doc;
      const DeserializationError err = deserializeJson(doc, webServer.arg("plain"));
      if (err) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
        return;
      }

      const String requestedUrl = doc["url"] | "";
      const String url = normalizeRadioUrl(requestedUrl);
      if (url.length() == 0) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid radio URL\"}");
        return;
      }

      if (WiFi.status() != WL_CONNECTED) {
        webServer.send(503, "application/json", "{\"ok\":false,\"error\":\"WiFi not connected\"}");
        return;
      }

      if (!ready_) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"Audio init failed\"}");
        return;
      }

      audio_.stopSong();
      if (!audio_.connecttohost(url.c_str())) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"Radio stream start failed\"}");
        return;
      }

      warmUpAudioDecoder(audio_);

      currentAudio_.path = url;
      clearTrackMetadata();
      playing_ = true;
      paused_ = false;

      StaticJsonDocument<192> response;
      response["ok"] = true;
      response["track"] = currentAudio_.path;
      String payload;
      serializeJson(response, payload);
      webServer.send(200, "application/json", payload);
      return;
    }

    case WebServerCommand::PauseToggle: {
      if (!ready_) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"Audio init failed\"}");
        return;
      }

      if (currentAudio_.path.length() == 0 || (!playing_ && !paused_)) {
        webServer.send(409, "application/json", "{\"ok\":false,\"error\":\"Nothing to pause or resume\"}");
        return;
      }

      if (!audio_.pauseResume()) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"Pause/resume failed\"}");
        return;
      }

      paused_ = !paused_;
      playing_ = !paused_;

      StaticJsonDocument<160> response;
      response["ok"] = true;
      response["paused"] = paused_;
      response["playing"] = playing_;
      String payload;
      serializeJson(response, payload);
      webServer.send(200, "application/json", payload);
      return;
    }

    case WebServerCommand::Stop: {
      if (ready_) {
        audio_.stopSong();
      }
      playing_ = false;
      paused_ = false;
      currentAudio_.path = "";
      clearTrackMetadata();

      StaticJsonDocument<128> response;
      response["ok"] = true;
      String payload;
      serializeJson(response, payload);
      webServer.send(200, "application/json", payload);
      return;
    }

    case WebServerCommand::Next: {
      String nextTrack;
      if (!findNextMusicFile(nextTrack)) {
        webServer.send(404, "application/json", "{\"ok\":false,\"error\":\"No music files found\"}");
        return;
      }

      String playbackPath;
      if (!resolveLocalPlaybackPath(nextTrack, playbackPath)) {
        webServer.send(404, "application/json", "{\"ok\":false,\"error\":\"Next track not found\"}");
        return;
      }

      String error;
      if (!startLocalTrack(playbackPath, error)) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + error + "\"}");
        return;
      }

      StaticJsonDocument<192> response;
      response["ok"] = true;
      response["track"] = currentAudio_.path;
      String payload;
      serializeJson(response, payload);
      webServer.send(200, "application/json", payload);
      return;
    }

    case WebServerCommand::Previous: {
      String prevTrack;
      if (!findPreviousMusicFile(prevTrack)) {
        webServer.send(404, "application/json", "{\"ok\":false,\"error\":\"No music files found\"}");
        return;
      }

      String playbackPath;
      if (!resolveLocalPlaybackPath(prevTrack, playbackPath)) {
        webServer.send(404, "application/json", "{\"ok\":false,\"error\":\"Previous track not found\"}");
        return;
      }

      String error;
      if (!startLocalTrack(playbackPath, error)) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + error + "\"}");
        return;
      }

      StaticJsonDocument<192> response;
      response["ok"] = true;
      response["track"] = currentAudio_.path;
      String payload;
      serializeJson(response, payload);
      webServer.send(200, "application/json", payload);
      return;
    }

    case WebServerCommand::SetVolume: {
      if (!webServer.hasArg("plain")) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing JSON body\"}");
        return;
      }

      StaticJsonDocument<128> doc;
      const DeserializationError err = deserializeJson(doc, webServer.arg("plain"));
      if (err || !doc.containsKey("volume")) {
        webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
        return;
      }

      int nextVolume = doc["volume"] | static_cast<int>(volume_);
      if (nextVolume < 0) {
        nextVolume = 0;
      }
      if (nextVolume > 21) {
        nextVolume = 21;
      }

      volume_ = static_cast<uint8_t>(nextVolume);
      if (ready_) {
        audio_.setVolume(volume_);
      }

      StaticJsonDocument<128> response;
      response["ok"] = true;
      response["volume"] = volume_;
      String payload;
      serializeJson(response, payload);
      webServer.send(200, "application/json", payload);
      return;
    }
  }
}

JsonDocument SoundController::handleGetDefaultAlarms(const String& folderPath) {
  // if the path doesnt start with kStandardAlarmsDir, then use kStandardAlarmsDir
  const String path = (folderPath.length() == 0) || !folderPath.startsWith(kStandardAlarmsDir) ? kStandardAlarmsDir : folderPath;

  JsonDocument doc = FsUtils::collectFiles(LittleFS,
                                           path,
                                           kMaxListedFiles,
                                           kSupportedFileExtensions,
                                           kSupportedFileExtensionCount);
  doc["root"] = kStandardAlarmsDir;
  return doc;
}