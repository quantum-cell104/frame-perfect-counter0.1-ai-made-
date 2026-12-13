#pragma once

#include <array>
#include <string>
#include <vector>

// Static, heuristic level analysis. No Geode dependency, so it can be
// compiled and tested on its own.
namespace fpscan {

constexpr std::array<int, 5> kFps = {24, 60, 80, 120, 240};

struct Spot {
    float x = 0.f;        // level X position (units)
    float y = 0.f;        // level Y position (units)
    float percent = 0.f;  // progress through the level
    float windowSec = 0.f;  // width of the passable window, in seconds
    float windowUnits = 0.f;  // width of the passable window, in units
    bool vertical = false;  // true = vertical gap (flying modes)
    int mode = 0;         // gamemode id at that point
};

struct Result {
    bool ok = false;
    std::string error;
    size_t objectCount = 0;
    size_t hazardCount = 0;
    float lengthUnits = 0.f;
    std::array<int, 5> counts{};  // candidates whose window <= 1 frame, per kFps entry
    std::vector<Spot> tightest;   // up to 8 narrowest windows
};

// levelData = the already decompressed level string ("kS38,...;1,8,2,...;...")
Result analyze(std::string const& levelData);

}  // namespace fpscan
