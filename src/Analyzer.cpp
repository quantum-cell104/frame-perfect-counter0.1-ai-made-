#include "Analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <unordered_map>

namespace fpscan {
namespace {

// ---------------------------------------------------------------------------
// TUNING TABLES - these values are ESTIMATES, not verified game data.
// If the results look off, this is the first place to adjust.
// ---------------------------------------------------------------------------

struct Shape {
    float w, h;
};

// Hazard hitbox sizes (units, at scale 1, rotation 0). Circles use a square
// bounding box of the same diameter.
std::unordered_map<int, Shape> const& hazardTable() {
    static std::unordered_map<int, Shape> const table = {
        // spikes
        {8, {6.f, 12.f}},
        {9, {6.f, 6.f}},
        {39, {6.f, 6.f}},
        {103, {6.f, 12.f}},
        {392, {4.f, 8.f}},
        // saws (diameter)
        {88, {60.f, 60.f}},
        {89, {44.f, 44.f}},
        {98, {28.f, 28.f}},
        {397, {60.f, 60.f}},
        {398, {44.f, 44.f}},
        {399, {28.f, 28.f}},
        {675, {60.f, 60.f}},
        {676, {44.f, 44.f}},
        {677, {28.f, 28.f}},
    };
    return table;
}

constexpr float kCubeSize = 30.f;
constexpr float kWaveSize = 10.f;
constexpr float kMiniFactor = 0.6f;
constexpr float kMaxGapScan = 120.f;     // only look at gaps up to this wide (units)
constexpr float kNeighbourRange = 160.f;  // x-distance in which hazards are paired
constexpr size_t kMaxNeighbours = 24;

// Gamemode ids (header kA2 / portals)
enum Mode { Cube = 0, Ship = 1, Ball = 2, Ufo = 3, Wave = 4, Robot = 5, Spider = 6, Swing = 7 };

bool isFlying(int m) {
    return m == Ship || m == Ufo || m == Wave || m == Swing;
}

// ---------------------------------------------------------------------------
// Parsing helpers
// ---------------------------------------------------------------------------

int toInt(std::string_view v) {
    return std::atoi(std::string(v).c_str());
}

float toFloat(std::string_view v) {
    return std::strtof(std::string(v).c_str(), nullptr);
}

// Calls cb(key, value) for every "key,value" pair in a comma separated chunk.
template <class F>
void forEachPair(std::string_view chunk, F&& cb) {
    size_t pos = 0;
    while (pos < chunk.size()) {
        size_t c1 = chunk.find(',', pos);
        if (c1 == std::string_view::npos) break;
        size_t c2 = chunk.find(',', c1 + 1);
        size_t end = (c2 == std::string_view::npos) ? chunk.size() : c2;
        cb(chunk.substr(pos, c1 - pos), chunk.substr(c1 + 1, end - (c1 + 1)));
        if (c2 == std::string_view::npos) break;
        pos = c2 + 1;
    }
}

float speedFromHeader(int v) {
    switch (v) {
        case 1: return 251.16f;  // 0.5x
        case 2: return 387.42f;  // 2x
        case 3: return 468.0f;   // 3x
        case 4: return 576.0f;   // 4x
        default: return 311.58f; // 1x
    }
}

// returns 0 if the id is not a speed portal
float speedFromPortal(int id) {
    switch (id) {
        case 200: return 251.16f;
        case 201: return 311.58f;
        case 202: return 387.42f;
        case 203: return 468.0f;
        case 1334: return 576.0f;
        default: return 0.f;
    }
}

// returns -1 if the id is not a gamemode portal
int modeFromPortal(int id) {
    switch (id) {
        case 12: return Cube;
        case 13: return Ship;
        case 47: return Ball;
        case 111: return Ufo;
        case 660: return Wave;
        case 745: return Robot;
        case 1331: return Spider;
        case 1933: return Swing;
        default: return -1;
    }
}

struct Obj {
    int id = 0;
    float x = 0.f, y = 0.f, rot = 0.f, scale = 1.f;
};

struct State {
    float speed = 311.58f;
    int mode = Cube;
    bool mini = false;
};

struct Event {
    float x;
    int kind;  // 0 speed, 1 mode, 2 mini
    float fval;
    int ival;
};

struct Hazard {
    float cx, cy;
    float x0, x1, y0, y1;
};

struct Gap {
    float x, y, sec, units;
    bool vertical;
    int mode;
};

bool rectsOverlap(float ax0, float ax1, float ay0, float ay1, float bx0, float bx1, float by0, float by1) {
    return ax0 < bx1 && bx0 < ax1 && ay0 < by1 && by0 < ay1;
}

}  // namespace

Result analyze(std::string const& data) {
    Result res;
    if (data.empty()) {
        res.error = "Level data is empty.";
        return res;
    }

    std::string_view all(data);
    size_t firstSemi = all.find(';');
    if (firstSemi == std::string_view::npos) {
        res.error = "Level data has no objects.";
        return res;
    }

    // ---- header -----------------------------------------------------------
    State start;
    forEachPair(all.substr(0, firstSemi), [&](std::string_view k, std::string_view v) {
        if (k == "kA4") start.speed = speedFromHeader(toInt(v));
        else if (k == "kA2") start.mode = toInt(v);
        else if (k == "kA3") start.mini = toInt(v) != 0;
    });

    // ---- objects ----------------------------------------------------------
    std::vector<Event> events;
    std::vector<Hazard> hazards;
    auto const& table = hazardTable();
    float maxX = 0.f;

    size_t pos = firstSemi + 1;
    while (pos < all.size()) {
        size_t semi = all.find(';', pos);
        size_t end = (semi == std::string_view::npos) ? all.size() : semi;
        std::string_view chunk = all.substr(pos, end - pos);
        pos = (semi == std::string_view::npos) ? all.size() : semi + 1;
        if (chunk.empty()) continue;

        Obj o;
        forEachPair(chunk, [&](std::string_view k, std::string_view v) {
            switch (toInt(k)) {
                case 1: o.id = toInt(v); break;
                case 2: o.x = toFloat(v); break;
                case 3: o.y = toFloat(v); break;
                case 6: o.rot = toFloat(v); break;
                case 32: o.scale = toFloat(v); break;
                default: break;
            }
        });
        if (o.id == 0) continue;

        ++res.objectCount;
        maxX = std::max(maxX, o.x);

        if (float s = speedFromPortal(o.id); s > 0.f) {
            events.push_back({o.x, 0, s, 0});
        } else if (int m = modeFromPortal(o.id); m >= 0) {
            events.push_back({o.x, 1, 0.f, m});
        } else if (o.id == 101) {
            events.push_back({o.x, 2, 0.f, 1});
        } else if (o.id == 99) {
            events.push_back({o.x, 2, 0.f, 0});
        } else if (auto it = table.find(o.id); it != table.end()) {
            float w = it->second.w * o.scale;
            float h = it->second.h * o.scale;
            // 90/270 degree rotation swaps width and height
            int quarter = static_cast<int>(std::lround(std::fabs(o.rot) / 90.f)) % 2;
            if (quarter == 1) std::swap(w, h);
            hazards.push_back({o.x, o.y, o.x - w / 2, o.x + w / 2, o.y - h / 2, o.y + h / 2});
        }
    }

    res.lengthUnits = maxX;
    res.hazardCount = hazards.size();

    if (res.objectCount == 0) {
        res.error = "No objects could be parsed from the level data.";
        return res;
    }

    // ---- speed / gamemode / size timeline ------------------------------------
    std::stable_sort(events.begin(), events.end(), [](Event const& a, Event const& b) { return a.x < b.x; });
    std::vector<std::pair<float, State>> timeline;
    {
        State cur = start;
        for (auto const& e : events) {
            if (e.kind == 0) cur.speed = e.fval;
            else if (e.kind == 1) cur.mode = e.ival;
            else cur.mini = e.ival != 0;
            timeline.emplace_back(e.x, cur);
        }
    }
    auto stateAt = [&](float x) {
        auto it = std::upper_bound(timeline.begin(), timeline.end(), x,
                                   [](float v, auto const& p) { return v < p.first; });
        if (it == timeline.begin()) return start;
        return std::prev(it)->second;
    };

    // ---- gap search -----------------------------------------------------------
    std::sort(hazards.begin(), hazards.end(), [](Hazard const& a, Hazard const& b) { return a.cx < b.cx; });

    std::vector<Gap> gaps;
    std::vector<size_t> nb;
    float const maxWindowSec = 1.f / static_cast<float>(kFps.front());  // widest window we care about (1 frame @ 24fps)

    for (size_t i = 0; i < hazards.size(); ++i) {
        auto const& a = hazards[i];
        nb.clear();
        for (size_t j = i + 1; j < hazards.size() && hazards[j].cx - a.cx <= kNeighbourRange && nb.size() < kMaxNeighbours; ++j) {
            nb.push_back(j);
        }

        for (size_t j : nb) {
            auto const& b = hazards[j];
            float gx = std::max(b.x0 - a.x1, a.x0 - b.x1);
            float gy = std::max(b.y0 - a.y1, a.y0 - b.y1);

            State st = stateAt((a.cx + b.cx) * 0.5f);
            bool flying = isFlying(st.mode);

            float gap = 0.f;
            bool vertical = false;
            // rectangle of the free gap, used to check nothing else blocks it
            float rx0, rx1, ry0, ry1;

            if (!flying) {
                // ground modes: two hazards side by side, player has to land/pass in between
                if (!(gy < -2.f && gx > 0.f && gx <= kMaxGapScan)) continue;
                gap = gx;
                rx0 = std::min(a.x1, b.x1);
                rx1 = std::max(a.x0, b.x0);
                ry0 = std::max(a.y0, b.y0);
                ry1 = std::min(a.y1, b.y1);
            } else {
                // flying modes: two hazards stacked, player flies through the vertical gap
                if (!(gx < -2.f && gy > 0.f && gy <= kMaxGapScan)) continue;
                gap = gy;
                vertical = true;
                rx0 = std::max(a.x0, b.x0);
                rx1 = std::min(a.x1, b.x1);
                ry0 = std::min(a.y1, b.y1);
                ry1 = std::max(a.y0, b.y0);
            }

            float playerSize = (st.mode == Wave ? kWaveSize : kCubeSize) * (st.mini ? kMiniFactor : 1.f);
            float margin = gap - playerSize;
            if (margin <= 0.f) continue;  // player does not fit at all

            // mini wave moves 2 units vertically per unit horizontally
            float moveFactor = (vertical && st.mode == Wave && st.mini) ? 2.f : 1.f;
            float sec = margin / (st.speed * moveFactor);
            if (sec > maxWindowSec) continue;  // wider than 1 frame even at 24 FPS

            // skip if another hazard sits inside the gap
            bool blocked = false;
            for (size_t k : nb) {
                if (k == j) continue;
                auto const& c = hazards[k];
                if (rectsOverlap(rx0, rx1, ry0, ry1, c.x0, c.x1, c.y0, c.y1)) {
                    blocked = true;
                    break;
                }
            }
            if (blocked) continue;

            gaps.push_back({(rx0 + rx1) * 0.5f, (ry0 + ry1) * 0.5f, sec, margin, vertical, st.mode});
        }
    }

    // ---- results ----------------------------------------------------------------
    for (auto const& g : gaps) {
        for (size_t f = 0; f < kFps.size(); ++f) {
            if (g.sec <= 1.f / static_cast<float>(kFps[f]) + 1e-7f) res.counts[f]++;
        }
    }

    std::sort(gaps.begin(), gaps.end(), [](Gap const& a, Gap const& b) { return a.sec < b.sec; });
    for (size_t i = 0; i < gaps.size() && i < 8; ++i) {
        auto const& g = gaps[i];
        Spot s;
        s.x = g.x;
        s.y = g.y;
        s.percent = maxX > 0.f ? std::min(100.f, g.x / maxX * 100.f) : 0.f;
        s.windowSec = g.sec;
        s.windowUnits = g.units;
        s.vertical = g.vertical;
        s.mode = g.mode;
        res.tightest.push_back(s);
    }

    res.ok = true;
    return res;
}

}  // namespace fpscan
