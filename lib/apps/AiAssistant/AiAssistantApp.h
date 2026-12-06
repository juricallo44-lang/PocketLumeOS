// AiAssistantApp — cloud AI chatbot powered by Google Gemini or NVIDIA NIM.
// Runs all inference in the cloud over verified HTTPS (NetService, Core 0);
// API keys and model choices are stored in NVS ("ai" namespace) and can be
// entered on-device or imported from a key file on SD/LittleFS.
#pragma once
#include "AppBase.h"

AppBase *createAiAssistantApp();
