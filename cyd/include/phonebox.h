#pragma once
#include <Arduino.h>

constexpr size_t MAX_SHORTCUTS = 24;
struct Shortcut { char id[80]; char label[65]; };
struct Snapshot {
    bool online = false, muted = false, playing = false;
    int cpu = -1, gpu = -1, ram = -1, cpuTemp = -1, gpuTemp = -1, volume = -1;
    char host[64] = "", track[97] = "", artist[97] = "", status[80] = "Starting...";
    Shortcut shortcuts[MAX_SHORTCUTS]{};
    size_t count = 0;
    uint32_t revision = 0;
};
void startPhoneBox();
Snapshot phoneBoxSnapshot();
bool phoneBoxCommand(const char *path);
String shortcutPath(const char *id);
