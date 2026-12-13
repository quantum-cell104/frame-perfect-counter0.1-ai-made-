#include <Geode/Geode.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>

#include "Analyzer.hpp"

using namespace geode::prelude;

namespace {

char const* modeName(int m) {
    switch (m) {
        case 0: return "cube";
        case 1: return "ship";
        case 2: return "ball";
        case 3: return "UFO";
        case 4: return "wave";
        case 5: return "robot";
        case 6: return "spider";
        case 7: return "swing";
        default: return "?";
    }
}

std::string buildReport(std::string const& levelName, fpscan::Result const& r) {
    std::string out;
    out += fmt::format("<cy>{}</c>\n", levelName);
    out += fmt::format("{} objects, {} hazards scanned\n\n", r.objectCount, r.hazardCount);

    out += "<cg>Frame-perfect candidates</c> (passable window of 1 frame or less):\n";
    for (size_t i = 0; i < fpscan::kFps.size(); ++i) {
        out += fmt::format("  <cy>{} FPS</c>: <cl>{}</c>\n", fpscan::kFps[i], r.counts[i]);
    }

    out += "\n<cg>Tightest spots</c>:\n";
    if (r.tightest.empty()) {
        out += "  none found\n";
    } else {
        int n = 1;
        for (auto const& s : r.tightest) {
            out += fmt::format(
                "  {}. {:.1f}% ({}, {} gap) - {:.2f} units = {:.2f} frames @240\n",
                n++, s.percent, modeName(s.mode), s.vertical ? "vertical" : "horizontal",
                s.windowUnits, s.windowSec * 240.f
            );
        }
    }

    out += "\n<cr>Heuristic estimate:</c> counts gaps between spikes/saws that are barely wider "
           "than the icon. It does not simulate the player, so real frame-perfect inputs "
           "(clicks, orbs, pads, slopes, blocks) are not detected.";
    return out;
}

}  // namespace

class $modify(FPLevelInfoLayer, LevelInfoLayer) {
    bool init(GJGameLevel* level, bool challenge) {
        if (!LevelInfoLayer::init(level, challenge)) return false;

        auto label = CCLabelBMFont::create("FP", "bigFont.fnt");
        auto spr = CircleButtonSprite::create(label, CircleBaseColor::Green, CircleBaseSize::Medium);
        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(FPLevelInfoLayer::onFramePerfectScan));
        btn->setID("frame-perfect-button"_spr);

        if (auto menu = this->getChildByID("left-side-menu")) {
            menu->addChild(btn);
            menu->updateLayout();
        } else {
            // Node IDs mod not installed: put our own menu on the left edge
            auto winSize = CCDirector::sharedDirector()->getWinSize();
            auto actionmenu = CCMenu::create();
            menu->setPosition({30.f, winSize.height / 2.f});
            menu->addChild(btn);
            this->addChild(menu);
        }

        return true;
    }

    void onFramePerfectScan(CCObject*) {
        std::string raw = m_level->m_levelString;
        if (raw.empty()) {
            FLAlertLayer::create(
                "Frame Perfect Scanner",
                "The level data is not available yet. Wait for the level to finish downloading and try again.",
                "OK"
            )->show();
            return;
        }

        // Online levels are base64+gzip; "kS" means it is already plain text.
        std::string data = raw;
        if (raw.rfind("kS", 0) != 0 && raw.rfind("kA", 0) != 0) {
            data = ZipUtils::decompressString(raw, false, 11);
        }

        auto result = fpscan::analyze(data);
        if (!result.ok) {
            FLAlertLayer::create("Frame Perfect Scanner", result.error, "OK")->show();
            return;
        }

        std::string name = m_level->m_levelName;
        std::string body = buildReport(name, result);

        // If this line fails to compile on your Geode version, replace the second
        // nullptr (button 2) with "" - the signature changed slightly in v6.
        FLAlertLayer::create(nullptr, "Frame Perfect Scanner", body, "Close", nullptr, 420.f, true, 300.f, 0.8f)->show();
    }
};
