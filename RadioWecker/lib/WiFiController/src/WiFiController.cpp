#include "WiFiController.h"

#include <WiFi.h>

#define WIFI_UPDATETASK_STACK_SIZE  10 * 1024
#define WIFI_UPDATETASK_PRIORITY    configMAX_PRIORITIES - 1

WiFiController::WiFiController()
  {}

bool WiFiController::initialize(const WifiConfig *default_config) {
  
  config_ = *default_config;

  WiFi.mode(WIFI_STA);
  wifiManager_.setConfigPortalBlocking(false);
  wifiManager_.setConfigPortalTimeout(config_.config_portal_timeout_sec);
  wifiManager_.setHostname(config_.hostname.c_str());
  wifiManager_.setWiFiAutoReconnect(true);

  connected_ = wifiManager_.autoConnect((config_.hostname + "-Setup").c_str());
  if (connected_) {
    Serial.println("WiFi: connected");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("WiFi: setup started");
  }
  wasConnected_ = connected_;

  if (xTaskCreate(updateTaskEntry,
                  "WiFiUpdate",
                  WIFI_UPDATETASK_STACK_SIZE,
                  this,
                  WIFI_UPDATETASK_PRIORITY,
                  &_updateTask) != pdPASS) {
    Serial.println("WiFi failed to create update task");
    return false;
  }

  return true;
}

void WiFiController::updateTaskEntry(void *arg) {
  static_cast<WiFiController*>(arg)->updateTask();
}

void WiFiController::updateTask() {

  vTaskDelay(pdMS_TO_TICKS(100));

  while (1) {
    wifiManager_.process();

    connected_ = (WiFi.status() == WL_CONNECTED);
    if (connected_ && !wasConnected_) {
      Serial.println("WiFi: reconnected");
      Serial.println(WiFi.localIP());
    } else if (!connected_ && wasConnected_) {
      Serial.println("WiFi: disconnected");
    }

    // if (!connected_) {
    //   const unsigned long nowMs = millis();
    //   if (static_cast<long>(nowMs - nextReconnectAttemptMs_) >= 0) {
    //     WiFi.reconnect();
    //     nextReconnectAttemptMs_ = nowMs + 10000UL;
    //   }
    // }

    wasConnected_ = connected_;

    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

bool WiFiController::connected() const {
  return connected_;
}
