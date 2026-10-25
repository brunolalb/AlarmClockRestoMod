#include "CLIController.h"

#include <WiFi.h>

#include <WebServerController.h>

#define CLI_UPDATETASK_STACK_SIZE   4 * 1024
#define CLI_UPDATETASK_PRIORITY     configMAX_PRIORITIES - 1

namespace {
String toCommandKey(const String& source) {
  String key = source;
  key.trim();
  key.toLowerCase();
  return key;
}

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

CLIController::CLIController( ClockController* clockController,
                              SdController* sdController,
                              AlarmController* alarmController,
                              WebServerController* webServerController,
                              ButtonReader* buttonReader)
    : clockController_(clockController),
      sdController_(sdController),
      alarmController_(alarmController),
      webServerController_(webServerController),
      buttonReader_(buttonReader) {}

bool CLIController::initialize() {
  if (xTaskCreate(updateTaskEntry,
                  "CLIUpdate",
                  CLI_UPDATETASK_STACK_SIZE,
                  this,
                  CLI_UPDATETASK_PRIORITY,
                  &_updateTask) != pdPASS) {
    Serial.println("CLI failed to create update task");
    return false;
  }

  Serial.println("\n\nCommand Line Interface ready. Type 'help' for commands.\n");
  return true;
}

void CLIController::updateTaskEntry(void *arg) {
  static_cast<CLIController *>(arg)->updateTask();
}

void CLIController::updateTask() {
  String inputBuffer_;

  while (true) {
    while (Serial.available() > 0) {
      const char c = static_cast<char>(Serial.read());
      if (c == '\r') {
        continue;
      }

      if (c == '\n') {
        handleCommand(inputBuffer_);
        inputBuffer_ = "";
        continue;
      }

      if (inputBuffer_.length() < 96) {
        inputBuffer_ += c;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void CLIController::handleCommand(const String& rawCommand) {
  const String command = toCommandKey(rawCommand);
  if (command.length() == 0) {
    return;
  }

  if (command == "help" || command == "?") {
    printHelp();
    return;
  }

  if (command == "wifi") {
    printWifi();
    return;
  }

  if (command == "status") {
    printModuleStatus();
    return;
  }

  if (command == "buttons") {
    printButtonStates();
    return;
  }

  if (command == "reboot") {
    Serial.println("Rebooting...");
    ESP.restart();
    return;
  }

  String output;
  output.reserve(96);
  output += "Unknown command: ";
  output += rawCommand;
  output += "\nType 'help' for available commands.\n";
  Serial.print(output);
}

void CLIController::printHelp() const {
  String output;
  output.reserve(192);
  output =
      "Commands:\n"
      "  help      - Show this help\n"
      "  wifi      - Print WiFi connection details\n"
      "  status    - Print system/module state\n"
      "  buttons   - Print the state of all buttons\n"
      "  reboot    - Reboot the system\n";
  Serial.print(output);
}

void CLIController::printWifi() const {
  String output;
  output.reserve(128);

  if (WiFi.status() != WL_CONNECTED) {
    output = "WiFi: disconnected\n";
    Serial.print(output);
    return;
  }

  output += "WiFi SSID: ";
  output += WiFi.SSID();
  output += '\n';
  output += "WiFi RSSI: ";
  output += String(WiFi.RSSI());
  output += " dBm\n";
  output += "IP: ";
  output += WiFi.localIP().toString();
  output += '\n';

  Serial.print(output);
}

void CLIController::printModuleStatus() const {
  String output;
  output.reserve(320);

  output += "Module status:\n";

  output += "  wifi: ";
  output += (WiFi.status() == WL_CONNECTED ? "connected" : "disconnected");
  output += '\n';

  output += "  webserver: ";
  output += (webServerController_ && webServerController_->isReady() ? "running" : "stopped");
  output += '\n';

  output += "  clock: ";
  if (!clockController_ || !clockController_->isReady()) {
    output += "not ready";
  } else {
    output += "ready, external rtc ";
    if (!clockController_->externalRTCReady()) {
      output += "NOK";
    } else {
      output += "ok";
    }
    output += ", ntp ";
    char buffer[32];
    struct tm ntpLastSync = clockController_->ntpLastSynchronized();
    strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &ntpLastSync);
    output += buffer;
  }
  output += '\n';

  output += "  sd: ";
  if (!sdController_ || !sdController_->isReady()) {
    output += "not ready";
  } else {
    output += "ready, free ";
    output += formatBytes(sdController_->availableBytes());
    output += "/";
    output += formatBytes(sdController_->totalBytes());
  }
  output += '\n';

  output += "  alarm: ";
  if (!alarmController_) {
    output += "not initialized";
  } else {
    output += "initialized, configured alarms=";
    output += String(alarmController_->alarmCount());
  }
  output += '\n';

  Serial.print(output);
}

void CLIController::printButtonStates() const {
  if (!buttonReader_) {
    Serial.println("Buttons reader not initialized");
    return;
  }

  const ButtonReader::ButtonsStates& states = buttonReader_->states();
  String output;
  output.reserve(256);
  output = "Button states (1=active, 0=inactive):\n";
  output += "  RADIO_OFF: ";
  output += String(states.states.RADIO_OFF);
  output += "\n  RADIO_ON: ";
  output += String(states.states.RADIO_ON);
  output += "\n  RADIO_AUTOM: ";
  output += String(states.states.RADIO_AUTOM);
  output += "\n  RADIO_ALARM: ";
  output += String(states.states.RADIO_ALARM);
  output += "\n  RADIO_MW: ";
  output += String(states.states.RADIO_MW);
  output += "\n  RADIO_FM: ";
  output += String(states.states.RADIO_FM);
  output += "\n  RADIO_AFC: ";
  output += String(states.states.RADIO_AFC);
  output += "\n  DISPLAY_SLOW: ";
  output += String(states.states.DISPLAY_SLOW);
  output += "\n  DISPLAY_FAST: ";
  output += String(states.states.DISPLAY_FAST);
  output += "\n  DISPLAY_SLEEP_TOP: ";
  output += String(states.states.DISPLAY_SLEEP_TOP);
  output += "\n  DISPLAY_SIGNAL: ";
  output += String(states.states.DISPLAY_SIGNAL);
  output += "\n  DISPLAY_TIME: ";
  output += String(states.states.DISPLAY_TIME);
  output += "\n  DISPLAY_SLEEP_FRONT: ";
  output += String(states.states.DISPLAY_SLEEP_FRONT);
  output += "\n  DISPLAY_ILLUM: ";
  output += String(states.states.DISPLAY_ILLUM);
  output += '\n';
  Serial.print(output);
}
