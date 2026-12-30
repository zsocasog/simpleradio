#pragma once
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>

void webServerBegin();
void webServerRadioReady();
void webServerLoop();
void processRebootRequest();
bool queuePlayerCommand(const JsonDocument& cmd);
void requestStateSave();
bool broadcastState(bool forceDisplay = false);
void notifyStationArtworkReady();
