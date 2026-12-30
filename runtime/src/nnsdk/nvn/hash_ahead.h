#pragma once
// The fingerprints of textures and meshes (did the CPU rewrite them?) on a thread of its own. A submit checks nearly the
// same memory as the same submit of the last frame, in the same order, so the thread goes through that list from the start
// of the submit, and NvnSubmit takes the results as it gets to them. What isn't done yet it does itself. The list is a
// frame old, so the game may have freed some of it: a read that faults is given up (watch::try_read).

#include <pthread.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "nnsdk/watch.h"

namespace nvn {

class HashAhead {
public:
    using Print = uint64_t (*)(const uint8_t*, size_t);

    // NvnSubmit, with the executor lock held from start() to stop(): nothing listed can be unmapped meanwhile (forget()).
    void start(uint64_t frame) {
        submit_ = frame == frame_ ? submit_ + 1 : 0;
        frame_ = frame;
        if (submit_ >= kSubmits) return;
        if (!started_) {
            started_ = true;
            std::thread([this] { loop(); }).detach();  // lives as long as the process
        }
        jobs_.swap(lists_[submit_]);
        lists_[submit_].clear();
        written_.fill(0);
        index_.assign(index_.size(), 0);
        while (index_.size() < jobs_.size() * 2) index_.assign(std::max<size_t>(index_.size() * 2, 1024), 0);
        for (size_t k = 0; k < jobs_.size(); k++) {
            size_t slot = slot_of(jobs_[k].data, jobs_[k].size);
            while (index_[slot]) slot = (slot + 1) & (index_.size() - 1);
            index_[slot] = static_cast<uint32_t>(k + 1);
        }
        __atomic_store_n(&active_, true, __ATOMIC_RELEASE);
        {
            std::lock_guard lock(mutex_);
            next_ = 0;
            open_ = true;
        }
        work_.notify_one();
    }

    void stop() {
        if (!active_) return;
        __atomic_store_n(&active_, false, __ATOMIC_RELEASE);
        std::unique_lock lock(mutex_);
        __atomic_store_n(&open_, false, __ATOMIC_RELAXED);
        done_.wait(lock, [this] { return !busy_; });
    }

    uint64_t print(const uint8_t* data, size_t size, Print how) {
        if (!active_) return how(data, size);
        lists_[submit_].push_back({data, size, how});
        if (Job* job = find(data, size, how)) {
            uint8_t state = kWaiting;
            if (!__atomic_compare_exchange_n(&job->state, &state, kTaken, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
                while (state == kRunning) state = __atomic_load_n(&job->state, __ATOMIC_ACQUIRE);
                if (state == kDone && !was_written(data, size)) return job->print;
            }
        }
        return how(data, size);
    }

    // The executor itself wrote game memory: what was fingerprinted there in this submit no longer counts. Any thread
    // (a readback is delivered by whoever waits for the fence), after its write.
    void written(uint64_t address, size_t size) {
        if (!__atomic_load_n(&active_, __ATOMIC_ACQUIRE) || !size) return;
        for (uint64_t page = address >> kPageBits; page <= (address + size - 1) >> kPageBits; page++)
            __atomic_fetch_or(&written_[page / 64 % written_.size()], uint64_t{1} << (page % 64), __ATOMIC_RELEASE);
    }

    // With the executor lock: this memory is about to be unmapped.
    void forget(const uint8_t* data, size_t size) {
        for (auto& list : lists_)
            std::erase_if(list, [&](const Job& job) { return job.data < data + size && data < job.data + job.size; });
    }

private:
    enum : uint8_t { kWaiting, kRunning, kDone, kTaken };
    struct Job {
        const uint8_t* data;
        size_t size;
        Print how;
        uint64_t print = 0;
        uint8_t state = kWaiting;
    };
    static constexpr size_t kSubmits = 16;  // of a frame; the ones past it do their own
    static constexpr int kPageBits = 16;

    size_t slot_of(const uint8_t* data, size_t size) const {
        return ((reinterpret_cast<uint64_t>(data) ^ size << 40) * 0x9E3779B97F4A7C15ULL >> 32) & (index_.size() - 1);
    }
    Job* find(const uint8_t* data, size_t size, Print how) {
        if (jobs_.empty()) return nullptr;
        for (size_t slot = slot_of(data, size); index_[slot]; slot = (slot + 1) & (index_.size() - 1)) {
            Job& job = jobs_[index_[slot] - 1];
            if (job.data == data && job.size == size && job.how == how) return &job;
        }
        return nullptr;
    }
    bool was_written(const uint8_t* data, size_t size) const {
        const uint64_t address = reinterpret_cast<uint64_t>(data);
        for (uint64_t page = address >> kPageBits; page <= (address + size - 1) >> kPageBits; page++)
            if (__atomic_load_n(&written_[page / 64 % written_.size()], __ATOMIC_ACQUIRE) & uint64_t{1} << (page % 64)) return true;
        return false;
    }
    void run_jobs() {
        while (__atomic_load_n(&open_, __ATOMIC_RELAXED) && next_ < jobs_.size()) {
            Job& job = jobs_[next_++];
            uint8_t state = kWaiting;
            if (!__atomic_compare_exchange_n(&job.state, &state, kRunning, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) continue;
            running_ = &job;
            job.print = job.how(job.data, job.size);
            __atomic_store_n(&job.state, kDone, __ATOMIC_RELEASE);
        }
    }
    void loop() {
        pthread_setname_np(pthread_self(), "HashAhead");
        std::unique_lock lock(mutex_);
        for (;;) {
            work_.wait(lock, [this] { return open_ && next_ < jobs_.size(); });
            busy_ = true;
            lock.unlock();
            while (!nnsdk::watch::try_read([](void* self) { static_cast<HashAhead*>(self)->run_jobs(); }, this))
                __atomic_store_n(&running_->state, kTaken, __ATOMIC_RELEASE);  // unmapped: left to whoever asks for it
            lock.lock();
            busy_ = false;
            done_.notify_all();
        }
    }

    std::array<std::vector<Job>, kSubmits> lists_;  // what each submit of the last frame checked
    std::vector<Job> jobs_;                         // the list the thread is on
    std::vector<uint32_t> index_ = std::vector<uint32_t>(1024);
    std::array<uint64_t, 1024> written_{};
    uint64_t frame_ = 0;
    size_t submit_ = 0;
    bool active_ = false, started_ = false;

    std::mutex mutex_;
    std::condition_variable work_, done_;
    size_t next_ = 0;
    Job* running_ = nullptr;  // the thread's job, for a read that faults
    bool open_ = false, busy_ = false;
};

}  // namespace nvn
