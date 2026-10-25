#pragma once

#include <Arduino.h>

#include <FreeRTOS.h>
#include <freertos/task.h>

#include <WiFiManager.h>


class WiFiController {
 public:
  struct WifiConfig {
    String hostname;
    uint16_t config_portal_timeout_sec;
  };
  WiFiController();

  bool initialize(const WifiConfig *default_config);
  bool connected() const;

 private:
  static void updateTaskEntry(void *arg);
  void updateTask();

  WiFiManager wifiManager_;

  WifiConfig config_;
  TaskHandle_t _updateTask;

  bool connected_ = false;
  bool wasConnected_ = false;
  unsigned long nextReconnectAttemptMs_ = 0;
};