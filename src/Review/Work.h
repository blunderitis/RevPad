#pragma once
#include "Session.h"
#include <chrono>
#include <future>

namespace Review
{
// The worker owns a copy because a modal progress dialog continues to
// dispatch workspace status notifications. Only the UI adopts its result.
struct Work
{
    enum class Job { Checkpoint, Ranges, Files, Signatures };
    const Job operation;
    Session session;
    Ranges ranges;
    Changes files;
    std::vector<SignatureSource> sources;
    std::atomic_bool stop{false};
    std::future<void> worker;

    Work(const Session& source, Job job) : operation(job), session(source), worker(std::async(std::launch::async, [this, job] {
        switch (job)
        {
            case Job::Checkpoint: session.saveCheckpoint(stop); break;
            case Job::Signatures: sources = session.signatureSources(stop); break;
            case Job::Ranges: ranges = session.ranges(stop); break;
            case Job::Files: files = session.changes(stop); break;
        }
    }))
    {
    }

    bool ready() { return worker.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }
    bool quick() { return worker.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready; }
    bool finish()
    {
        try { worker.get(); }
        catch (const std::exception&) { if (!stop) throw; return false; }
        return !stop || operation == Job::Checkpoint;
    }
};
}
