#pragma once
#include <string>
#include <vector>

namespace winhowdy {

enum class LivenessMode {
    Off = 0,
    Standard = 1, // frame-to-frame micro-motion + variance check
    Strict = 2    // stronger motion delta across confirmation frames
};

struct AppConfig {
    bool enabled = true;
    bool enableOnLogon = true;      // Sign-in screen / cold boot after restart
    bool enableOnUnlock = true;     // Lock screen
    bool autoStartScan = true;      // Automatically start searching for face
    bool verboseLogging = false;

    int cameraIndex = 0;            // Default Windows RGB camera (0 = first RGB cam)
    std::string preferredCameraId;  // Optional symbolic link for exact camera

    float matchThreshold = 0.42f;   // Cosine similarity threshold (0.30 - 0.75)
    int scanTimeoutSec = 6;         // Max seconds to search before falling back
    int confirmFrames = 2;          // Consecutive matching frames required
    int warmupFrames = 2;           // Initial frames skipped for auto-exposure
    int minBrightness = 22;         // 0-255 average luminance warning threshold
    int maxFailedAttempts = 3;      // Auto-retry budget before requiring manual click

    LivenessMode livenessMode = LivenessMode::Standard;

    std::string enrolledUsername;   // Windows username (e.g. "alex")
    std::string enrolledDomain;     // Local machine name or domain (e.g. ".")
    std::string enrolledSid;        // User SID string for exact CP matching

    bool Load(const std::wstring& path);
    bool Save(const std::wstring& path) const;
};

struct FaceProfile {
    std::string id;                 // Unique id (timestamp/counter)
    std::string name;               // e.g. "Default", "Glasses", "Dim Room"
    std::string username;           // Associated Windows user
    std::string createdAt;          // ISO-like timestamp
    std::vector<std::vector<float>> embeddings; // Multiple pose L2-normalized 128-d vectors
};

struct ProfileStore {
    std::vector<FaceProfile> profiles;

    bool Load(const std::wstring& path);
    bool Save(const std::wstring& path) const;
    void RemoveById(const std::string& id);
    size_t TotalEmbeddings() const;
};

} // namespace winhowdy
