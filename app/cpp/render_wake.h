// SPDX-License-Identifier: GPL-2.0-only
// Wakes the render thread when the core has new lines. The GUI thread takes no part: it may be busy.
#pragma once
#include <QQuickWindow>
#include <QRunnable>
#include <QThread>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>

class RenderWake {
public:
    // render thread. draw is called in it too
    void attach(QQuickWindow *window, std::function<void()> draw) {
        detach();
        auto target = std::make_shared<Target>();
        target->window = window;
        target->threaded = QThread::currentThread() != window->thread();
        target->draw = std::move(draw);
        std::lock_guard lock(mutex_);
        target_ = std::move(target);
    }
    // render thread, until the window is destroyed
    void detach() {
        std::lock_guard lock(mutex_);
        if (target_) target_->draw = nullptr;
        target_.reset();
    }
    // Any core thread. Several calls before drawing give one drawing
    void call() {
        std::lock_guard lock(mutex_);  // the window lives until target_ is cleared
        if (!target_ || target_->pending.exchange(true)) return;
        if (target_->threaded)
            target_->window->scheduleRenderJob(new Job(target_), QQuickWindow::NoStage);
        else  // without a separate render thread Qt would run the job right here, in the core thread
            QMetaObject::invokeMethod(target_->window, [job = std::make_shared<Job>(target_)] { job->run(); }, Qt::QueuedConnection);
    }

private:
    struct Target {
        QQuickWindow *window = nullptr;
        bool threaded = false;
        std::function<void()> draw;
        std::atomic<bool> pending{false};
    };
    struct Job final : QRunnable {
        explicit Job(std::shared_ptr<Target> t) : target(std::move(t)) {}
        // For a minimized window Qt deletes the job without running it
        ~Job() override { target->pending = false; }
        void run() override {
            if (target->draw) target->draw();
        }
        std::shared_ptr<Target> target;
    };

    std::mutex mutex_;
    std::shared_ptr<Target> target_;
};
