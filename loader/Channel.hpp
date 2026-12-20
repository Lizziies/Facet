#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace channel {

struct Release {
    std::string tag;
    std::string version;
    std::string loaderUrl;
    std::string sumsUrl;
    bool prerelease = false;
};

enum class Pick { none, update, offer };

struct Choice {
    Pick pick = Pick::none;
    std::optional<Release> release;
};

std::string coreVersion(std::string v);
std::vector<int> parseParts(std::string v);
bool isNewer(const std::string& candidate, const std::string& installed);
bool isBeta(std::string_view version);
// stable versions and betas update themselves, test builds such as 0.3.13-module25 never do
bool updates(std::string_view version);
// beta: the player takes betas; declined: the core version of the last beta offer the player turned down
Choice choose(const std::vector<Release>& releases, const std::string& installed, bool beta, const std::string& declined);

}
