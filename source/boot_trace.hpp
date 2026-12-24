#pragma once
#include <atomic>
#include <cstring>
#include <cstdio>

// One startup producer and one bounded background writer. No dynamic allocation
// or filesystem operation while holding the lock.
namespace startup {
static char history[12288]{};
static size_t length;
static std::atomic_flag busy = ATOMIC_FLAG_INIT;
static std::atomic<bool> finishing{false};
static Thread worker{};
static bool running;
static void lock() {
    while (busy.test_and_set(std::memory_order_acquire)) svcSleepThread(100000);
}
static void unlock() { busy.clear(std::memory_order_release); }
static void record(const char* line) {
    lock();
    const size_t n = strnlen(line, 256);
    if (length + n + 1 <= sizeof history) {
        memcpy(history + length, line, n);
        length += n;
        history[length++] = '\n';
    }
    unlock();
}

static bool writeSnapshot(const char* data, size_t size) {
    constexpr const char* name = "/PS5Launcher-HOME-106.log";
    FsFileSystem sd{};
    if (R_FAILED(fsOpenSdCardFileSystem(&sd))) return false;
    FsFile f{};
    Result rc = fsFsOpenFile(&sd, name, FsOpenMode_Write | FsOpenMode_Append, &f);
    if (R_FAILED(rc) && R_SUCCEEDED(fsFsCreateFile(&sd, name, 0, 0)))
        rc = fsFsOpenFile(&sd, name, FsOpenMode_Write | FsOpenMode_Append, &f);
    if (R_SUCCEEDED(rc)) {
        rc = fsFileWrite(&f, 0, data, size, FsWriteOption_Flush);
        if (R_SUCCEEDED(rc)) rc = fsFileSetSize(&f, size);
        if (R_SUCCEEDED(rc)) rc = fsFileFlush(&f);
        fsFileClose(&f);
    }
    fsFsClose(&sd);
    return R_SUCCEEDED(rc);
}

static void traceWorker(void*) {
    char snapshot[sizeof history];
    size_t saved = 0;
    for (int attempt = 0; attempt < 240; ++attempt) {
        bool last = finishing.load(std::memory_order_acquire);
        lock();
        size_t n = length;
        if (n != saved) memcpy(snapshot, history, n);
        unlock();
        if (n != saved && writeSnapshot(snapshot, n)) saved = n;
        if (last) break;
        svcSleepThread(250000000);
    }
}
static void start() {
    if (R_FAILED(threadCreate(&worker, traceWorker, nullptr, nullptr, 0x18000, 44, -2))) return;
    if (R_FAILED(threadStart(&worker))) { threadClose(&worker); return; }
    running = true;
}
static void stop() {
    if (!running) return;
    finishing.store(true, std::memory_order_release);
    threadWaitForExit(&worker);
    threadClose(&worker);
    running = false;
}
}
