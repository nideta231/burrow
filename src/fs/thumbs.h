// Thumbnails, shared with every other Linux file manager through the freedesktop cache
// (~/.cache/thumbnails/{normal,large}/<md5 of the file URI>.png). Missing ones are made on a
// background thread: images in-process (stb_image), videos/PDF/WebP through ffmpegthumbnailer,
// ffmpeg or pdftoppm when installed. Textures live in a small LRU so memory stays flat.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "imgui.h"

namespace app {

std::string md5Hex(const std::string& data);
bool thumbnailable(const std::string& name);

class Thumbs {
public:
    ~Thumbs();
    void start(std::function<void()> wake);
    void stop();
    // Texture for `path` if ready (0 otherwise; the request is queued). large = 256 px class.
    ImTextureID get(const std::string& path, int64_t mtime, uint64_t size, bool large, float* aspect = nullptr);
    void uploadPending();  // main thread, once per frame: turns decoded pixels into GL textures
    void trim();           // drops least recently used textures above the cap
    void forgetQueue();    // navigation changed: drop requests nobody will see
    size_t textureCount() const { return cache_.size(); }

private:
    struct Entry {
        unsigned tex = 0;
        int w = 0, h = 0;
        double used = 0;
        bool failed = false;
        bool pending = false;
    };
    struct Req {
        std::string key, path;
        int64_t mtime;
        uint64_t size;
        bool large;
    };
    struct Done {
        std::string key;
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;
    };
    void worker();
    bool produce(const Req& r, Done& out);

    std::unordered_map<std::string, Entry> cache_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Req> queue_;
    std::vector<Done> done_;
    std::vector<std::thread> threads_;
    bool stop_ = false;
    std::function<void()> wake_;
    uint64_t frame_ = 0;
};

}  // namespace app
