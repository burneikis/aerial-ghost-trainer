#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/plugin/PluginSettingsWindow.h"

#include <memory>
#include <string>
#include <vector>

#include "imgui.h"

extern std::shared_ptr<CVarManagerWrapper> _globalCvarManager;

inline void LOG(const std::string& s) {
    if (_globalCvarManager) _globalCvarManager->log(s);
}
