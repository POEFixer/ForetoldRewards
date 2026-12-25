// FR_Jobs.h — the hand-over between the drawing thread and the plugin's one worker thread (pure: no
// PluginSDK.h; test/test_jobs.cpp).
//
// Only the newest job counts: posting one replaces a job not yet taken, drops a result not yet read
// and makes the job being worked on stale. All of it is one locked step, so a worker that finishes
// at once cannot have its result dropped as if it were the previous job's. Only pointers move under
// the lock: nothing allocates, copies or faults while it is held.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

namespace FR {

template <class Job, class Result>
class JobMailbox {
public:
    // ---- drawing thread ----
    void Post(std::unique_ptr<Job> job) {
        std::unique_ptr<Result> dropped;   // freed after the lock, as the replaced job is
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_gen.fetch_add(1, std::memory_order_relaxed);
            m_finished = false;
            dropped = std::move(m_result);
            std::swap(m_job, job);
        }
        m_cv.notify_one();
    }

    // No job and no result counts any more.
    void Cancel() {
        std::unique_ptr<Job> job;
        std::unique_ptr<Result> dropped;
        std::lock_guard<std::mutex> lk(m_mutex);
        m_gen.fetch_add(1, std::memory_order_relaxed);
        m_finished = false;
        job = std::move(m_job);
        dropped = std::move(m_result);
    }

    // True once when the newest job has ended. `out` is null when the job failed.
    bool Poll(std::unique_ptr<Result>& out) {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_finished) return false;
        m_finished = false;
        out = std::move(m_result);
        return true;
    }

    // Stop: Take returns null and every job is stale, until Open. Join the worker after it.
    void Stop() {
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_stop.store(true, std::memory_order_relaxed);
        }
        m_cv.notify_all();
    }
    void Open() {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_stop.store(false, std::memory_order_relaxed);
    }

    // ---- worker thread ----
    // Waits for a job; null = stopped.
    std::unique_ptr<Job> Take(uint64_t& gen) {
        std::unique_lock<std::mutex> lk(m_mutex);
        m_cv.wait(lk, [&] { return m_job != nullptr || m_stop.load(std::memory_order_relaxed); });
        if (m_stop.load(std::memory_order_relaxed)) return nullptr;
        gen = m_gen.load(std::memory_order_relaxed);
        return std::move(m_job);
    }

    // Whether the job of `gen` no longer counts (two plain loads: cheap enough for every step).
    bool Stale(uint64_t gen) const {
        return m_stop.load(std::memory_order_relaxed) || m_gen.load(std::memory_order_relaxed) != gen;
    }

    // The end of the job of `gen`, null when it failed. Ignored when the job is no longer the newest.
    void Publish(uint64_t gen, std::unique_ptr<Result> result) {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_gen.load(std::memory_order_relaxed) != gen) return;
        std::swap(m_result, result);
        m_finished = true;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::unique_ptr<Job> m_job;         // posted, not yet taken
    std::unique_ptr<Result> m_result;   // published, not yet read
    bool m_finished = false;            // the newest job has ended
    std::atomic<uint64_t> m_gen{ 0 };
    std::atomic<bool> m_stop{ false };
};

}  // namespace FR
