#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <limits.h>
#include "move_command.h"
#include "command_gate.h"
#include "tank_drive.h"

// Измените оба пароля перед использованием устройства.
constexpr char WIFI_NAME[] = "Gruzdy-ESP32";
constexpr char WIFI_PASSWORD[] = "Gruzdy2026";
constexpr char WEB_USER[] = "admin";
constexpr char WEB_PASSWORD[] = "motor2026";
constexpr uint32_t STEP_PIN = 25;
constexpr uint32_t DIR_PIN = 26;
constexpr uint32_t STEP_INTERVAL_US = 10000;
constexpr uint32_t STEP_PULSE_US = 10;

struct DriveChannel {
  uint8_t enable;
  uint8_t inForward;
  uint8_t inReverse;
  int8_t lastDirection;
};
DriveChannel leftDrive = {32, 27, 14, 0};
DriveChannel rightDrive = {33, 18, 19, 0};
constexpr uint32_t DRIVE_PWM_HZ = 2000;
constexpr uint32_t DRIVE_PWM_MAX = 255;
constexpr uint32_t DRIVE_WATCHDOG_US = 20000;

WebServer server(80);
MotorMove motor;
portMUX_TYPE motorMux = portMUX_INITIALIZER_UNLOCKED;
hw_timer_t* stepTimer = nullptr;
uint32_t moveStartedAt = 0;
uint32_t stepIntervalUs = STEP_INTERVAL_US;
CommandGate gate(0);
DriveLease drive(0);
DriveLease actuator(0);
StepCounter actuatorSteps;
int8_t actuatorDirection = 0;
SemaphoreHandle_t driveMutex = nullptr;
bool driveReady = false;

extern const char PAGE[] asm("_binary_src_index_html_start");

void IRAM_ATTR onStepTimer() {
  portENTER_CRITICAL_ISR(&motorMux);
  if (motor.busy() && static_cast<uint32_t>(micros() - moveStartedAt) >= stepIntervalUs) {
    digitalWrite(STEP_PIN, HIGH);
    delayMicroseconds(STEP_PULSE_US);
    digitalWrite(STEP_PIN, LOW);
    motor.step();
    actuatorSteps.step(actuatorDirection);
    if (!motor.busy() && actuatorDirection) {
      actuatorDirection = 0;
      actuator.stop();
    }
  }
  portEXIT_CRITICAL_ISR(&motorMux);
}

bool motorBusy() {
  portENTER_CRITICAL(&motorMux);
  bool busy = motor.busy();
  portEXIT_CRITICAL(&motorMux);
  return busy;
}

String commandToken(uint32_t boot, uint32_t version) {
  return String(boot) + "-" + String(version);
}

String stepToken() {
  return commandToken(gate.boot(), gate.version());
}

bool authorize() {
  if (server.authenticate(WEB_USER, WEB_PASSWORD)) return true;
  server.requestAuthentication();
  return false;
}

bool authorizeCommand() {
  if (!authorize()) return false;
  if (server.header("Origin") != "http://192.168.4.1") {
    server.send(403, "text/plain; charset=utf-8", "Недопустимый источник запроса");
    return false;
  }
  return true;
}

void handleMove() {
  if (!authorizeCommand()) return;
  if (!stepTimer) {
    server.send(503, "text/plain; charset=utf-8", "Таймер двигателя недоступен");
    return;
  }
  portENTER_CRITICAL(&motorMux);
  const bool unavailable = motor.busy() || actuator.active();
  portEXIT_CRITICAL(&motorMux);
  if (unavailable) {
    server.send(409, "text/plain; charset=utf-8", "Двигатель уже вращается");
    return;
  }
  uint32_t steps = 0;
  uint32_t intervalUs = 0;
  const String revolutions = server.arg("revolutions");
  const String direction = server.arg("direction");
  if (!parseRevolutions(revolutions.c_str(), steps) ||
      !parseSpeed(server.arg("speed").c_str(), intervalUs) ||
      (direction != "0" && direction != "1")) {
    server.send(400, "text/plain; charset=utf-8", "Некорректные параметры");
    return;
  }
  if (server.arg("token") != stepToken()) {
    server.send(409, "text/plain; charset=utf-8", "Команда устарела");
    return;
  }
  gate.accept(gate.boot(), gate.version());
  timerStop(stepTimer);
  timerWrite(stepTimer, 0);
  timerAlarm(stepTimer, intervalUs, true, 0);
  portENTER_CRITICAL(&motorMux);
  digitalWrite(DIR_PIN, direction == "1" ? HIGH : LOW);
  stepIntervalUs = intervalUs;
  moveStartedAt = micros();
  motor.start(steps);
  portEXIT_CRITICAL(&motorMux);
  timerStart(stepTimer);
  server.send(200, "text/plain; charset=utf-8", "Запущено");
}

bool setupDriveChannel(const DriveChannel& channel) {
  pinMode(channel.enable, OUTPUT);
  digitalWrite(channel.enable, LOW);
  pinMode(channel.inForward, OUTPUT);
  pinMode(channel.inReverse, OUTPUT);
  digitalWrite(channel.inForward, LOW);
  digitalWrite(channel.inReverse, LOW);
  return ledcAttach(channel.enable, DRIVE_PWM_HZ, 8) && ledcWrite(channel.enable, 0);
}

void setDriveChannel(DriveChannel& channel, int8_t power) {
  if (power == 0) {
    ledcWrite(channel.enable, 0);
    return;
  }
  const int8_t direction = power > 0 ? 1 : -1;
  if (direction != channel.lastDirection) {
    if (channel.lastDirection != 0) {
      ledcWrite(channel.enable, 0);
      // Wait for the PWM duty update before reversing the bridge.
      delayMicroseconds(2 * 1000000 / DRIVE_PWM_HZ);
    }
    digitalWrite(channel.inForward, direction > 0 ? HIGH : LOW);
    digitalWrite(channel.inReverse, direction < 0 ? HIGH : LOW);
    channel.lastDirection = direction;
  }
  ledcWrite(channel.enable, abs(power) * DRIVE_PWM_MAX / 100);
}

void disableDriveOutputs() {
  ledcWrite(leftDrive.enable, 0);
  ledcWrite(rightDrive.enable, 0);
}

void stopDrive(const String* sessionToken = nullptr) {
  if (!driveReady) return;
  xSemaphoreTake(driveMutex, portMAX_DELAY);
  if (!sessionToken) {
    drive.stop();
    disableDriveOutputs();
  } else {
    const uint32_t version = drive.sessionVersion();
    if (*sessionToken == commandToken(drive.boot(), version) && drive.stop(version)) {
      disableDriveOutputs();
    }
  }
  xSemaphoreGive(driveMutex);
}

void driveWatchdog(void*) {
  xSemaphoreTake(driveMutex, portMAX_DELAY);
  if (drive.expire(millis())) disableDriveOutputs();
  xSemaphoreGive(driveMutex);
  portENTER_CRITICAL(&motorMux);
  if (actuator.expire(millis())) {
    motor.stop();
    actuatorDirection = 0;
    digitalWrite(STEP_PIN, LOW);
  }
  portEXIT_CRITICAL(&motorMux);
}

bool setupDrive() {
  const bool leftReady = setupDriveChannel(leftDrive);
  const bool rightReady = setupDriveChannel(rightDrive);
  if (!leftReady || !rightReady) return false;
  driveMutex = xSemaphoreCreateMutex();
  if (!driveMutex) return false;
  drive = DriveLease(esp_random());
  esp_timer_create_args_t config{};
  config.callback = driveWatchdog;
  config.name = "drive";
  esp_timer_handle_t watchdog = nullptr;
  return esp_timer_create(&config, &watchdog) == ESP_OK &&
         esp_timer_start_periodic(watchdog, DRIVE_WATCHDOG_US) == ESP_OK;
}

bool authorizeDrive() {
  if (!authorizeCommand()) return false;
  if (driveReady) return true;
  server.send(503, "text/plain; charset=utf-8", "Привод недоступен");
  return false;
}

void sendDriveToken(uint32_t version) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", "{\"token\":\"" + commandToken(drive.boot(), version) + "\"}");
}

void handleDrivePrepare() {
  if (!authorizeDrive()) return;
  xSemaphoreTake(driveMutex, portMAX_DELAY);
  const bool offered = drive.offer(millis());
  const uint32_t version = drive.version();
  xSemaphoreGive(driveMutex);
  if (offered) sendDriveToken(version);
  else server.send(409, "text/plain; charset=utf-8", "Тяга уже включена");
}

void handleDrive() {
  if (!authorizeDrive()) return;
  const String token = server.arg("token");
  const bool starting = server.hasArg("direction");
  const bool steering = server.hasArg("x") || server.hasArg("y");
  WheelPower wheels{};
  uint8_t power = 0;
  bool valid = !(starting || steering) || parseDrivePower(server.arg("power").c_str(), power);
  if (valid && steering) {
    int8_t x = 0, y = 0;
    valid = !starting && parseDriveAxis(server.arg("x").c_str(), x) &&
            parseDriveAxis(server.arg("y").c_str(), y);
    if (valid) wheels = mixDriveAxes(x, y, power);
  } else if (valid && starting) {
    WheelDirections directions{};
    valid = parseDriveDirection(server.arg("direction").c_str(), directions);
    if (valid) {
      wheels = {static_cast<int8_t>(directions.left * power),
                static_cast<int8_t>(directions.right * power)};
    }
  }
  if (!valid) {
    server.send(400, "text/plain; charset=utf-8", "Некорректная команда тяги");
    return;
  }
  xSemaphoreTake(driveMutex, portMAX_DELAY);
  uint32_t version = drive.version();
  bool accepted = false;
  if (token == commandToken(drive.boot(), version)) {
    const uint32_t now = millis();
    if (steering) accepted = drive.steer(now, version);
    else if (starting) accepted = drive.start(now, version);
    else accepted = drive.renew(now, version);
    if (accepted && (starting || steering)) {
      setDriveChannel(leftDrive, wheels.left);
      setDriveChannel(rightDrive, wheels.right);
    }
    version = drive.version();
  }
  xSemaphoreGive(driveMutex);
  if (accepted) sendDriveToken(version);
  else server.send(409, "text/plain; charset=utf-8", "Команда тяги устарела");
}

void handleStop() {
  if (!authorizeCommand()) return;
  stopDrive();
  gate.stop();
  portENTER_CRITICAL(&motorMux);
  motor.stop();
  actuator.stop();
  actuatorDirection = 0;
  digitalWrite(STEP_PIN, LOW);
  portEXIT_CRITICAL(&motorMux);
  server.send(200, "text/plain; charset=utf-8", "Остановлено");
}

void setup() {
  pinMode(STEP_PIN, OUTPUT);
  pinMode(DIR_PIN, OUTPUT);
  digitalWrite(STEP_PIN, LOW);
  digitalWrite(DIR_PIN, LOW);
  delay(100);
  Serial.begin(115200);
  driveReady = setupDrive();
  if (!driveReady) Serial.println("Drive initialization failed");
  stepTimer = timerBegin(1000000);
  if (stepTimer) {
    timerAttachInterrupt(stepTimer, &onStepTimer);
    timerAlarm(stepTimer, STEP_INTERVAL_US, true, 0);
  } else {
    Serial.println("Motor timer initialization failed");
  }
  WiFi.mode(WIFI_AP);
  if (!WiFi.softAP(WIFI_NAME, WIFI_PASSWORD)) Serial.println("Wi-Fi AP failed");
  gate = CommandGate(esp_random());
  actuator = DriveLease(esp_random());
  Serial.print("Open http://"); Serial.println(WiFi.softAPIP());
  const char* headers[] = {"Origin"};
  server.collectHeaders(headers, 1);
  server.on("/", HTTP_GET, []() { if (authorize()) server.send_P(200, "text/html; charset=utf-8", PAGE); });
  server.on("/status", HTTP_GET, []() {
    if (!authorize()) return;
    portENTER_CRITICAL(&motorMux);
    const bool running = motor.busy();
    const int32_t steps = actuatorSteps.steps();
    portEXIT_CRITICAL(&motorMux);
    String state = running ? "{\"busy\":true" : "{\"busy\":false";
    state += ",\"ready\":";
    state += stepTimer ? "true" : "false";
    state += ",\"token\":\"" + stepToken() + "\",\"actuatorSteps\":" + String(steps) + "}";
    server.send(200, "application/json", state);
  });
  server.on("/move", HTTP_POST, handleMove);
  server.on("/actuator/prepare", HTTP_POST, []() {
    if (!authorizeCommand()) return;
    if (!stepTimer || !driveReady) { server.send(503, "text/plain", "Привод недоступен"); return; }
    const uint32_t now = millis();
    portENTER_CRITICAL(&motorMux);
    const bool offered = !motor.busy() && actuator.offer(now);
    const uint32_t version = actuator.version();
    const uint32_t boot = actuator.boot();
    portEXIT_CRITICAL(&motorMux);
    if (!offered) { server.send(409, "text/plain", "Актуатор занят"); return; }
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", "{\"token\":\"" + commandToken(boot, version) + "\"}");
  });
  server.on("/actuator", HTTP_POST, []() {
    if (!authorizeCommand()) return;
    uint32_t interval = 0;
    const String direction = server.arg("direction");
    if ((direction != "0" && direction != "1") || !parseSpeed(server.arg("speed").c_str(), interval)) {
      server.send(400, "text/plain", "Некорректные параметры"); return;
    }
    const String token = server.arg("token");
    const uint32_t now = millis();
    portENTER_CRITICAL(&motorMux);
    const uint32_t expectedVersion = actuator.version();
    const uint32_t expectedBoot = actuator.boot();
    portEXIT_CRITICAL(&motorMux);
    const bool matches = token == commandToken(expectedBoot, expectedVersion);
    portENTER_CRITICAL(&motorMux);
    const bool initial = !motor.busy();
    const bool accepted = matches && actuator.steer(now, expectedVersion);
    if (accepted && initial) {
      actuatorDirection = direction == "1" ? 1 : -1;
      digitalWrite(DIR_PIN, direction == "1" ? HIGH : LOW);
      stepIntervalUs = interval;
      moveStartedAt = micros();
      motor.start(48000);
    }
    const uint32_t version = actuator.version();
    const uint32_t boot = actuator.boot();
    portEXIT_CRITICAL(&motorMux);
    if (!accepted) { server.send(409, "text/plain", "Команда актуатора устарела"); return; }
    if (initial) {
      timerStop(stepTimer);
      timerWrite(stepTimer, 0);
      timerAlarm(stepTimer, interval, true, 0);
      timerStart(stepTimer);
    }
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", "{\"token\":\"" + commandToken(boot, version) + "\"}");
  });
  server.on("/actuator/stop", HTTP_POST, []() {
    if (!authorizeCommand()) return;
    const String token = server.arg("token");
    portENTER_CRITICAL(&motorMux);
    const uint32_t sessionVersion = actuator.sessionVersion();
    const uint32_t boot = actuator.boot();
    portEXIT_CRITICAL(&motorMux);
    const bool matches = token == commandToken(boot, sessionVersion);
    portENTER_CRITICAL(&motorMux);
    if (matches && actuator.stop(sessionVersion)) {
      motor.stop();
      actuatorDirection = 0;
      digitalWrite(STEP_PIN, LOW);
    }
    portEXIT_CRITICAL(&motorMux);
    server.send(200, "text/plain", "OK");
  });
  server.on("/stop", HTTP_POST, handleStop);
  server.on("/drive/prepare", HTTP_POST, handleDrivePrepare);
  server.on("/drive", HTTP_POST, handleDrive);
  server.on("/drive/stop", HTTP_POST, []() {
    if (!authorizeCommand()) return;
    const String token = server.arg("token");
    stopDrive(&token);
    server.send(200, "text/plain; charset=utf-8", "Тяга отключена");
  });
  server.begin();
}

void loop() {
  server.handleClient();
}
