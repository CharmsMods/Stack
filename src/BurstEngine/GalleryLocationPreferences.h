#pragma once

#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>

namespace Stack::BurstEngine {

struct GalleryLocation {
    std::filesystem::path folder;
    bool filmstrip = false, properties = true;
};

// Read once on the catalog worker. Explicit changes use a separate, lazy writer
// so opening a slow folder cannot delay saving the user's view choice.
class GalleryLocationPreferences {
public:
    static GalleryLocation Read();
    ~GalleryLocationPreferences();
    void RememberFolder(std::filesystem::path folder);
    void RememberMode(bool filmstrip);
    void RememberProperties(bool visible);
private:
    void Queue(std::optional<std::filesystem::path> folder, std::optional<bool> mode, std::optional<bool> properties = {});
    void Write();
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<std::filesystem::path> folder_;
    std::optional<bool> mode_, properties_;
    bool stop_=false;
    std::thread worker_;
};
}
