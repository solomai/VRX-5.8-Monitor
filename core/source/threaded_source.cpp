// SPDX-License-Identifier: GPL-2.0-only
#include "source/threaded_source.h"

#include "log/log.h"
#include "platform/threads.h"

namespace vrx {

Time Pacer::next(uint32_t &skipped) {
    skipped = 0;
    if (!paced_) return Clock::now();
    if (count_ == 0) start_ = Clock::now();
    count_++;
    const double late = std::chrono::duration<double>(Clock::now() - start_).count() - static_cast<double>(count_) * bank_;
    if (late > kMostLate) {
        skipped = static_cast<uint32_t>(late / bank_);
        count_ += skipped;
    }
    const Time captured = start_ + seconds(static_cast<double>(count_) * bank_);
    platform::sleep_until(captured);
    return captured;
}

ThreadedSource::~ThreadedSource() { stop(); }

void ThreadedSource::start(BankSink sink, std::function<void()> changed) {
    stop();
    sink_ = std::move(sink);
    changed_ = std::move(changed);
    stop_ = false;
    set_status(VRX_LINK_OPENING);
    thread_ = std::thread([this] {
        platform::name_thread("vrx-source", platform::Priority::Highest);
        try {
            run();
        } catch (const std::exception &e) {
            log::add("source: %s", e.what());
            set_status(VRX_LINK_FAILED, VRX_ERROR_INTERNAL);
        }
    });
}

void ThreadedSource::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

SourceStatus ThreadedSource::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

void ThreadedSource::set_status(vrx_link link, vrx_error error) {
    {
        std::lock_guard lock(mutex_);
        status_ = {.link = link, .error = error};
    }
    if (changed_) changed_();
}

}  // namespace vrx
