#include "config.hpp"
#include "paths.hpp"
#include "logger.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <algorithm>
#include <cmath>

using json = nlohmann::json;

namespace winhowdy {

bool AppConfig::Load(const std::wstring& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        return false;
    }
    try {
        json j;
        in >> j;
        enabled = j.value("enabled", enabled);
        enableOnLogon = j.value("enableOnLogon", enableOnLogon);
        enableOnUnlock = j.value("enableOnUnlock", enableOnUnlock);
        autoStartScan = j.value("autoStartScan", autoStartScan);
        verboseLogging = j.value("verboseLogging", verboseLogging);

        cameraIndex = j.value("cameraIndex", cameraIndex);
        preferredCameraId = j.value("preferredCameraId", preferredCameraId);

        matchThreshold = j.value("matchThreshold", matchThreshold);
        scanTimeoutSec = j.value("scanTimeoutSec", scanTimeoutSec);
        confirmFrames = j.value("confirmFrames", confirmFrames);
        warmupFrames = j.value("warmupFrames", warmupFrames);
        minBrightness = j.value("minBrightness", minBrightness);
        maxFailedAttempts = j.value("maxFailedAttempts", maxFailedAttempts);

        int lm = j.value("livenessMode", static_cast<int>(livenessMode));
        if (lm < 0) lm = 0;
        if (lm > 2) lm = 2;
        livenessMode = static_cast<LivenessMode>(lm);

        enrolledUsername = j.value("enrolledUsername", enrolledUsername);
        enrolledDomain = j.value("enrolledDomain", enrolledDomain);
        enrolledSid = j.value("enrolledSid", enrolledSid);

        // Clamp sane bounds
        matchThreshold = std::clamp(matchThreshold, 0.25f, 0.85f);
        scanTimeoutSec = std::clamp(scanTimeoutSec, 2, 30);
        confirmFrames = std::clamp(confirmFrames, 1, 6);
        warmupFrames = std::clamp(warmupFrames, 0, 10);
        minBrightness = std::clamp(minBrightness, 0, 120);
        maxFailedAttempts = std::clamp(maxFailedAttempts, 1, 10);

        log::SetVerbose(verboseLogging);
        return true;
    } catch (const std::exception& e) {
        log::Error(std::string("Config load failed: ") + e.what());
        return false;
    }
}

bool AppConfig::Save(const std::wstring& path) const {
    paths::EnsureDataDir();
    json j = {
        {"enabled", enabled},
        {"enableOnLogon", enableOnLogon},
        {"enableOnUnlock", enableOnUnlock},
        {"autoStartScan", autoStartScan},
        {"verboseLogging", verboseLogging},
        {"cameraIndex", cameraIndex},
        {"preferredCameraId", preferredCameraId},
        {"matchThreshold", matchThreshold},
        {"scanTimeoutSec", scanTimeoutSec},
        {"confirmFrames", confirmFrames},
        {"warmupFrames", warmupFrames},
        {"minBrightness", minBrightness},
        {"maxFailedAttempts", maxFailedAttempts},
        {"livenessMode", static_cast<int>(livenessMode)},
        {"enrolledUsername", enrolledUsername},
        {"enrolledDomain", enrolledDomain},
        {"enrolledSid", enrolledSid}
    };

    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) {
        log::Error("Config save failed: cannot open file");
        return false;
    }
    out << j.dump(2) << "\n";
    return out.good();
}

bool ProfileStore::Load(const std::wstring& path) {
    profiles.clear();
    std::ifstream in(path);
    if (!in.is_open()) {
        return false;
    }
    try {
        json j;
        in >> j;
        if (!j.contains("profiles") || !j["profiles"].is_array()) {
            return true;
        }
        for (const auto& item : j["profiles"]) {
            FaceProfile p;
            p.id = item.value("id", "");
            p.name = item.value("name", "Default");
            p.username = item.value("username", "");
            p.createdAt = item.value("createdAt", "");
            if (item.contains("embeddings") && item["embeddings"].is_array()) {
                for (const auto& emb : item["embeddings"]) {
                    if (!emb.is_array() || emb.empty()) continue;
                    std::vector<float> v;
                    v.reserve(emb.size());
                    for (const auto& val : emb) {
                        v.push_back(val.get<float>());
                    }
                    // Ensure normalized
                    double normSq = 0.0;
                    for (float x : v) normSq += static_cast<double>(x) * x;
                    if (normSq > 1e-8) {
                        float inv = static_cast<float>(1.0 / std::sqrt(normSq));
                        for (float& x : v) x *= inv;
                        p.embeddings.push_back(std::move(v));
                    }
                }
            }
            if (!p.embeddings.empty()) {
                profiles.push_back(std::move(p));
            }
        }
        return true;
    } catch (const std::exception& e) {
        log::Error(std::string("Profiles load failed: ") + e.what());
        return false;
    }
}

bool ProfileStore::Save(const std::wstring& path) const {
    paths::EnsureDataDir();
    json arr = json::array();
    for (const auto& p : profiles) {
        json embs = json::array();
        for (const auto& e : p.embeddings) {
            embs.push_back(e);
        }
        arr.push_back({
            {"id", p.id},
            {"name", p.name},
            {"username", p.username},
            {"createdAt", p.createdAt},
            {"embeddings", embs}
        });
    }
    json j = { {"profiles", arr} };
    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) {
        log::Error("Profiles save failed: cannot open file");
        return false;
    }
    out << j.dump(2) << "\n";
    return out.good();
}

void ProfileStore::RemoveById(const std::string& id) {
    profiles.erase(
        std::remove_if(profiles.begin(), profiles.end(),
                       [&id](const FaceProfile& p) { return p.id == id; }),
        profiles.end());
}

size_t ProfileStore::TotalEmbeddings() const {
    size_t total = 0;
    for (const auto& p : profiles) total += p.embeddings.size();
    return total;
}

} // namespace winhowdy
