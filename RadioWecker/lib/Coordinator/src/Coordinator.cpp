#include "Coordinator.h"

#include <DisplayManager.h>
#include <ClockController.h>
#include <GeneralConfigController.h>
#include <WebServerController.h>
#include <ButtonReader.h>
#include <SoundController.h>
#include <SoftwareConfig.h>

#define COORDINATOR_QUEUE_LENGTH      16

#define COORDINATOR_STACKSIZE_BYTES   30 * 1024
#define COORDINATOR_PRIORITY          configMAX_PRIORITIES - 1

Coordinator::Coordinator(DisplayManager *display,
                         ClockController *clockController,
                         GeneralConfigController *generalConfigController,
                         WebServerController *webServerController,
                         AlarmController *alarmController,
                         ButtonReader *buttonReader,
                         SoundController *soundController) : 
    state_(State::Startup), 
    queue_(nullptr), 
    task_(nullptr),
    display_(display),
    clockController_(clockController),
    generalConfigController_(generalConfigController),
    webServerController_(webServerController),
    alarmController_(alarmController),
    buttonReader_(buttonReader),
    soundController_(soundController) {}


bool Coordinator::begin() {
  queue_ = xQueueCreate(COORDINATOR_QUEUE_LENGTH, sizeof(Event));
  if (!queue_) {
    Serial.println("Coordinator: failed to create queue");
    return false;
  }
  if (xTaskCreate(taskEntry, 
                  "Coordinator", 
                  COORDINATOR_STACKSIZE_BYTES, 
                  this, 
                  COORDINATOR_PRIORITY, 
                  &task_) != pdPASS) {
    Serial.println("Coordinator: failed to create task");
    return false;
  }
  return true;
}

bool Coordinator::postEvent(const Event &event, TickType_t timeout) {
  return queue_ && xQueueSend(queue_, &event, timeout) == pdTRUE;
}

bool Coordinator::postEventFromISR(const Event &event) {
  if (!queue_) return false;
  BaseType_t woken = pdFALSE;
  bool ok = xQueueSendFromISR(queue_, &event, &woken) == pdTRUE;
  if (woken) portYIELD_FROM_ISR();
  return ok;
}

void Coordinator::taskEntry(void *arg) {
  static_cast<Coordinator *>(arg)->run();
}

void Coordinator::run() {
  postEvent({EventType::_ENTER, 0});
  for (;;) {
    handleEvent();
    // small delay to prevent task starvation
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

void Coordinator::handleEvent() {
  Event event;
  if (xQueueReceive(queue_, &event, portMAX_DELAY) == pdTRUE) {
    switch (state_) {
      case State::Startup: state_startup(event); break;
      case State::Idle:    state_idle(event);    break;
      case State::Alarm:   state_alarm(event);   break;
    }
  }
}

void Coordinator::transitionTo(State next) {
  if (next == state_) return;
  postEvent({EventType::_EXIT, 0});
  handleEvent();
  state_ = next;
  postEvent({EventType::_ENTER, 0});
}

bool Coordinator::basic_event_handler(const Event &event) {
    switch (event.type) {
    case EventType::NewTime:
        // Handle new time event
        display_->showTimeHHMM(event.value);
        break;
    case EventType::NewConfig: {
        // Handle new config event
        clockController_->applyTimeConfig(generalConfigController_->timezonePosix(),
                                          generalConfigController_->timeOffsetMinutes());
        display_->setBrightness(generalConfigController_->brightness());
        WebServerController::WebserverConfig webserverCfg = {
            .port = DEFAULT_WEB_SERVER_PORT,
            .ftpUsername = generalConfigController_->ftpUsername(),
            .ftpPassword = generalConfigController_->ftpPassword()
        };
        webServerController_->reconfigure(&webserverCfg);
        break;
      }
    default:
        // Handle other events
        return false;
    }
    return true;
}

void Coordinator::state_startup(const Event &event) {
  Serial.println("coordinator: state_startup: " + String(static_cast<int>(event.type)));
  switch (event.type) {
  case EventType::_ENTER:
      display_->showTimeHHMM(8888);
      break;
  case EventType::_EXIT:
      // Handle exiting the Startup state
      break;
  case EventType::StartupDone:
      transitionTo(State::Idle);
      break;
  }
}

void Coordinator::state_idle(const Event &event) {
  Serial.println("coordinator: state_idle: " + String(static_cast<int>(event.type)));
  if (basic_event_handler(event)) return;
  switch (event.type) {
    case EventType::_ENTER:
      // Handle entering the Idle state
      break;
    case EventType::_EXIT:
      // Handle exiting the Idle state
      break;
    case EventType::AlarmTriggered:
      transitionTo(State::Alarm);
      break;
  }
}

void Coordinator::state_alarm(const Event &event) {
  Serial.println("coordinator: state_alarm: " + String(static_cast<int>(event.type)));
  if (basic_event_handler(event)) return;
  switch (event.type) {
    case EventType::AlarmTriggered:
    case EventType::_ENTER: {
      // get the alarm info
      AlarmController::AlarmSettings alarm_settings;
      alarmController_->getAlarmInfo(&alarm_settings);
      // start the sound
      String error;
      bool ok;
      ok = soundController_->startAudio(alarm_settings.soundSource, 
                                        alarm_settings.soundPath, 
                                        error,
                                        alarm_settings.soundVolume, 
                                        alarm_settings.soundStartAt);
      if (!ok) {
        Serial.println("coordinator: failed to start audio: " + error);
        // use the default alarm
        String defaultAlarmPath;
        SoundController::SoundSource defaultSource;
        alarmController_->getDefaultAlarm(&defaultAlarmPath, &defaultSource);
        ok = soundController_->startAudio(defaultSource, 
                                          defaultAlarmPath, 
                                          error,
                                          alarm_settings.soundVolume, 
                                          alarm_settings.soundStartAt);
        if (!ok) {
          Serial.println("coordinator: failed to start default audio: " + error);
        }
      }

      buttonReader_->setupUpdateInterval(ButtonReader::UpdateInterval::FAST);
      break;
    }
    case EventType::_EXIT: {
      String error;
      bool ok;
      soundController_->stopAudio();
      ok = soundController_->startAudio(SoundController::DEFAULT_EFFECTS_SOURCE, 
                                        SoundController::DEFAULT_EFFECTS_SUCCESS, 
                                        error, 
                                        SoundController::DEFAULT_EFFECTS_VOLUME, 
                                        0);
      if (!ok) {
        Serial.println("coordinator: failed to start success audio: " + error);
      }
      buttonReader_->setupUpdateInterval(ButtonReader::UpdateInterval::NORMAL);
      break;
    }
    case EventType::ButtonStateChanged: {
      // Handle button state changed event
      ButtonReader::ButtonsStates buttonState;
      static unsigned long lastButtonPressTime = 0;
      buttonState.raw = event.value;
      if (buttonState.states.DISPLAY_SLEEP_TOP) {
        // Handle DISPLAY_SLEEP_TOP button press
        unsigned long currentTime = millis();
        unsigned long period = currentTime - lastButtonPressTime;
        // if the sleep button is pressed twice within 1 second, stop the alarm
        if ((period < 1000) && (period > 200)) { // debounce for 1 second
          alarmController_->sendMessage(AlarmController::Message::Stop);
          transitionTo(State::Idle);
        } else {
          alarmController_->sendMessage(AlarmController::Message::Sleep);
          soundController_->stopAudio();
        }
        lastButtonPressTime = currentTime;
      }
      break;
    }
  }
}
