#include "WebServerController.h"
#include "SoftwareConfig.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>

#define WEB_UPDATETASK_STACK_SIZE   30 * 1024
#define WEB_UPDATETASK_PRIORITY     configMAX_PRIORITIES - 1

namespace {
String formatBytes(uint64_t bytes) {
  const double kib = 1024.0;
  const double mib = kib * 1024.0;
  const double gib = mib * 1024.0;

  if (bytes >= static_cast<uint64_t>(gib)) {
    return String(bytes / gib, 2) + " GiB";
  }

  if (bytes >= static_cast<uint64_t>(mib)) {
    return String(bytes / mib, 2) + " MiB";
  }

  if (bytes >= static_cast<uint64_t>(kib)) {
    return String(bytes / kib, 2) + " KiB";
  }

  return String(static_cast<unsigned long>(bytes)) + " B";
}
}

WebServerController::WebServerController( AlarmController* alarmController,
                                          ClockController* clockController,
                                          SdController* sdController,
                                          SoundController* soundController,
                                          DisplayManager* displayManager,
                                          GeneralConfigController* generalConfigController)
    : alarmController_(alarmController),
      clockController_(clockController),
      sdController_(sdController),
      soundController_(soundController),
      displayManager_(displayManager),
      generalConfigController_(generalConfigController),
      webServer_(DEFAULT_WEB_SERVER_PORT) {}

bool WebServerController::beginFtpServer() {
  // todo: ftp server needs a review
  if (ftpStarted_) {
    return true;
  }

  if (!sdController_ || !sdController_->isReady()) {
    Serial.println("webserver: FTP not started (SD is not ready)");
    return false;
  }

  ftpServer_.begin(config_.ftpUsername.c_str(), 
                   config_.ftpPassword.c_str());
  ftpStarted_ = true;
  Serial.print("webserver: FTP on port 21 (user: ");
  Serial.print(config_.ftpUsername);
  Serial.println(")");

  return true;
}

bool WebServerController::initialize(const WebserverConfig* default_config) {
  config_ = *default_config;

  // setup the web server routes
  setupRoutes();

  // initialize the FTP server
  beginFtpServer();

  if (xTaskCreate(updateTaskEntry,
                  "WebUpdate",
                  WEB_UPDATETASK_STACK_SIZE,
                  this,
                  WEB_UPDATETASK_PRIORITY,
                  &_updateTask) != pdPASS) {
    Serial.println("WebServer: failed to create update task");
    return false;
  }

  Serial.print("web server: initialized");
  return true;
}

void WebServerController::updateTaskEntry(void *arg) {
  static_cast<WebServerController*>(arg)->updateTask();
}

void WebServerController::updateTask() {
  bool wifi_connected = false;
  TickType_t lastWakeTime;


  vTaskDelay(pdMS_TO_TICKS(1000));
  lastWakeTime = xTaskGetTickCount();

  // wait until wifi is connected to start the webserver
  while (!wifi_connected) {
    wifi_connected = WiFi.status() == WL_CONNECTED;
    if (wifi_connected) {
      ElegantOTA.begin(&webServer_);
      Serial.println("web server: ElegantOTA started");
      webServer_.begin(config_.port);
      break;
    }
    vTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(500));
  }
  ready_ = true;
  Serial.println("web server: started on port " + String(config_.port));
    
  while (1) {
    webServer_.handleClient();
    ElegantOTA.loop();
    if (ftpStarted_) {
      ftpServer_.handleFTP();
    }
    // yield to other tasks
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

WebServer& WebServerController::server() {
  return webServer_;
}

bool WebServerController::reconfigure(const WebserverConfig* config) {
  WebserverConfig new_config = *config;
  if (!config) {
    return false;
  }

  new_config.port = new_config.port == 0 ? config_.port : new_config.port;
  new_config.ftpUsername = new_config.ftpUsername.isEmpty() ? config_.ftpUsername : new_config.ftpUsername;
  new_config.ftpPassword = new_config.ftpPassword.isEmpty() ? config_.ftpPassword : new_config.ftpPassword;

  if (ftpStarted_) {
    ftpServer_.begin(new_config.ftpUsername.c_str(), new_config.ftpPassword.c_str());
  }

  if ((config_.port != new_config.port) && (ready_)) {
    webServer_.close();
    webServer_.begin(new_config.port);
  }

  config_ = new_config;

  return true;
}



bool WebServerController::ensureInternalFsMounted() {
  if (internalFsMounted_) {
    return true;
  }

  internalFsMounted_ = LittleFS.begin(true);
  return internalFsMounted_;
}

void WebServerController::serveFile(const char* path, const char* notFoundMessage, const char* contentType) {
  if (!ensureInternalFsMounted()) {
    webServer_.send(500, "text/plain", "LittleFS mount failed");
    return;
  }

  File page = LittleFS.open(path, FILE_READ);
  if (!page) {
    webServer_.send(404, "text/plain", notFoundMessage);
    return;
  }

  webServer_.streamFile(page, contentType);
  page.close();
}

void WebServerController::handleIndexPage() {
  serveFile("/index.html", "index.html not found");
}

void WebServerController::handleAlarmPage() {
  serveFile("/alarm.html", "alarm.html not found");
}

void WebServerController::handleConfigPage() {
  serveFile("/config.html", "config.html not found");
}

void WebServerController::handleUploadPage() {
  serveFile("/upload.html", "upload.html not found");
}

void WebServerController::handleSoundPage() {
  serveFile("/sound.html", "sound.html not found");
}

void WebServerController::handleStatusPage() {
  serveFile("/status.html", "status.html not found");
}

void WebServerController::handleGetStatus() {
  JsonDocument doc;

  doc["wifiConnected"] = WiFi.status() == WL_CONNECTED;
  doc["wifiSsid"] = WiFi.status() == WL_CONNECTED ? WiFi.SSID() : "";
  doc["wifiRssi"] = WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
  doc["ip"] = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "";

  doc["webserver"] = "running";

  String clockStatus;
  if (!clockController_ || !clockController_->isReady()) {
    clockStatus = "not ready";
  } else if (!clockController_->externalRTCReady()) {
    clockStatus = "ready, external rtc not ready";
  } else {
    clockStatus = "ready, external rtc ready";
  }
  doc["clock"] = clockStatus;
  if (clockController_) {
    char buffer[32];
    struct tm ntpLastSync = clockController_->ntpLastSynchronized();
    strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &ntpLastSync);
    doc["ntp"] = buffer;
  } else {
    doc["ntp"] = "";
  }

  if (!sdController_ || !sdController_->isReady()) {
    doc["sd"] = "not ready";
    doc["sdFree"] = "0 B";
    doc["sdTotal"] = "0 B";
  } else {
    doc["sd"] = "ready";
    doc["sdFree"] = formatBytes(sdController_->availableBytes());
    doc["sdTotal"] = formatBytes(sdController_->totalBytes());
  }

  if (!alarmController_) {
    doc["alarm"] = "not initialized";
    doc["alarmCount"] = 0;
  } else {
    doc["alarm"] = "initialized";
    doc["alarmCount"] = alarmController_->alarmCount();
  }

  doc["soundReady"] = soundController_ ? soundController_->isReady() : false;
  doc["soundPlaying"] = soundController_ ? soundController_->isPlaying() : false;
  doc["soundTrack"] = soundController_ ? soundController_->currentTrack() : "";

  String payload;
  serializeJson(doc, payload);
  webServer_.send(200, "application/json", payload);
}

void WebServerController::handleReboot() {
  if (webServer_.method() != HTTP_POST) {
    webServer_.send(405, "application/json", "{\"ok\":false,\"error\":\"Method not allowed\"}");
    return;
  }

  webServer_.send(200, "application/json", "{\"ok\":true,\"message\":\"Rebooting\"}");
  delay(200);
  ESP.restart();
}

void WebServerController::handleGetConfig() {
  JsonDocument doc;
  if (!generalConfigController_) {
    webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"General config controller not available\"}");
    return;
  }
  doc = generalConfigController_->json();

  String payload;
  serializeJson(doc, payload);
  webServer_.send(200, "application/json", payload);
}

void WebServerController::handleSaveConfig() {
  if (!generalConfigController_) {
    webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"General config controller not available\"}");
    return;
  }
  if (!webServer_.hasArg("plain")) {
    webServer_.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing JSON body\"}");
    return;
  }

  String answer = generalConfigController_->jsonToConfig(webServer_.arg("plain"));
  if (!answer.isEmpty()) {
    webServer_.send(400, "application/json", "{\"ok\":false,\"error\":\"" + answer + "\"}");
    return;
  }

  webServer_.send(200, "application/json", "{\"ok\":true}");
}

void WebServerController::setupRoutes() {
  webServer_.on("/", HTTP_GET, [this]() { handleIndexPage(); });
  webServer_.on("/alarm", HTTP_GET, [this]() { handleAlarmPage(); });
  webServer_.on("/config", HTTP_GET, [this]() { handleConfigPage(); });
  webServer_.on("/upload", HTTP_GET, [this]() { handleUploadPage(); });
  webServer_.on("/sound", HTTP_GET, [this]() { handleSoundPage(); });
  webServer_.on("/status", HTTP_GET, [this]() { handleStatusPage(); });
  webServer_.on("/common.css", HTTP_GET,
                [this]() { serveFile("/common.css", "common.css not found", "text/css"); });
  webServer_.on("/api/status", HTTP_GET, [this]() { handleGetStatus(); });
  webServer_.on("/api/reboot", HTTP_POST, [this]() { handleReboot(); });
  webServer_.on("/api/config", HTTP_GET, [this]() { handleGetConfig(); });
  webServer_.on("/api/config", HTTP_POST, [this]() { handleSaveConfig(); });

  // Alarms related
  webServer_.on("/api/alarms/config", HTTP_GET, [this]() {
    if (alarmController_) {
      JsonDocument doc = alarmController_->handleGetAlarmConfig();
      String payload;
      serializeJson(doc, payload);
      webServer_.send(200, "application/json", payload);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Alarm controller not available\"}");
    }
  });
  webServer_.on("/api/alarms/config", HTTP_POST, [this]() {
    if (alarmController_) {
      JsonDocument doc;
      const DeserializationError err = deserializeJson(doc, webServer_.arg("plain"));
      JsonDocument response = alarmController_->handleSaveAlarmConfig(doc);
      String payload;
      serializeJson(response, payload);
      webServer_.send(200, "application/json", payload);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Alarm controller not available\"}");
    }
  });
  webServer_.on("/api/sound/defaultAlarms", HTTP_GET, [this]() {
    if (soundController_) {
      JsonDocument doc = soundController_->handleGetDefaultAlarms(webServer_.arg("path"));
      String payload;
      serializeJson(doc, payload);
      const bool ok = doc["ok"] | false;
      webServer_.send(ok ? 200 : 400, "application/json", payload);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });

  // sound controller related
  webServer_.on("/api/sound/status", HTTP_GET, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::GetStatus);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });
  webServer_.on("/api/sound/play", HTTP_POST, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::Play);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });
  webServer_.on("/api/sound/radio", HTTP_POST, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::PlayRadio);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });
  webServer_.on("/api/sound/pause", HTTP_POST, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::PauseToggle);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });
  webServer_.on("/api/sound/next", HTTP_POST, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::Next);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });
  webServer_.on("/api/sound/prev", HTTP_POST, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::Previous);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });
  webServer_.on("/api/sound/stop", HTTP_POST, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::Stop);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });
  webServer_.on("/api/sound/volume", HTTP_POST, [this]() {
    if (soundController_) {
      soundController_->handleWebServerCommand(webServer_, SoundController::WebServerCommand::SetVolume);
    } else {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"Sound controller not available\"}");
    }
  });

  // sd card related
  webServer_.on("/api/sdcard/listMusicFiles", HTTP_GET, [this]() {
    if (!sdController_ || !sdController_->isReady()) {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"SD card not ready\"}");
      return;
    }
    sdController_->handleListFiles(webServer_,
                                  SoundController::kSupportedFileExtensions,
                                  SoundController::kSupportedFileExtensionCount);
  });
  webServer_.on("/api/sdcard/mkdir", HTTP_POST, [this]() { 
    if (!sdController_ || !sdController_->isReady()) {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"SD card not ready\"}");
      return;
    }
    sdController_->handleCreateFolder(webServer_); 
  });
  webServer_.on("/api/sdcard/delete", HTTP_POST, [this]() { 
    if (!sdController_ || !sdController_->isReady()) {
      webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"SD card not ready\"}");
      return;
    }
    sdController_->handleDeletePath(webServer_); 
  });
  webServer_.on("/api/sdcard/upload", HTTP_POST,
                [this]() { 
                  if (!sdController_ || !sdController_->isReady()) {
                    webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"SD card not ready\"}");
                    return;
                  }
                  sdController_->handleUploadCompleted(webServer_); 
                },
                [this]() { 
                  if (!sdController_ || !sdController_->isReady()) {
                    webServer_.send(500, "application/json", "{\"ok\":false,\"error\":\"SD card not ready\"}");
                    return;
                  }
                  sdController_->handleUploadFile(webServer_); 
                });

  // not found handler
  webServer_.onNotFound([this]() {
    webServer_.send(404, "application/json", "{\"ok\":false,\"error\":\"Not found\"}");
  });
}
