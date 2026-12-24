#pragma once

// Keep the same worker function and mutex/condition protocol in both modes.
// In HOME, use the native thread path already used by the startup trace.
// The context lives in a static owner and is never moved while running.
class ImageWorker {
    using Task = int (*)(void*);
    Task task = nullptr;
    void* arg = nullptr;
    Thread handle{};
    SDL_Thread* sdl = nullptr;
    bool native = false;

    static void entry(void* ptr) {
        auto* w = static_cast<ImageWorker*>(ptr);
        w->task(w->arg);
        SDL_TLSCleanup();
    }

public:
    ImageWorker() = default;
    ImageWorker(const ImageWorker&) = delete;
    ImageWorker& operator=(const ImageWorker&) = delete;
    explicit operator bool() const { return native || sdl != nullptr; }

    bool start(bool home, Task fn, const char* name, size_t bytes, void* owner) {
        if (*this) return false;
        if (!home) {
            sdl = SDL_CreateThreadWithStackSize(fn, name, bytes, owner);
            return sdl != nullptr;
        }
        task = fn;
        arg = owner;
        Result rc = threadCreate(&handle, entry, this, nullptr, bytes, 44, -2);
        if (R_FAILED(rc)) {
            traceResult("Image thread create", rc);
            return false;
        }
        rc = threadStart(&handle);
        if (R_FAILED(rc)) {
            traceResult("Image thread start", rc);
            threadClose(&handle);
            return false;
        }
        native = true;
        return true;
    }
    void join() {
        if (native) {
            threadWaitForExit(&handle);
            threadClose(&handle);
            native = false;
        }
        if (sdl) {
            SDL_WaitThread(sdl, nullptr);
            sdl = nullptr;
        }
    }
};
