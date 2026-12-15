#pragma once
#include "controls.h"
#include <condition_variable>
#include <mutex>
#include <functional>
#include <stop_token>

namespace wave {
using Publish = std::function<void(State const&)>;
struct Inbox {
    std::mutex lock;
    std::condition_variable_any cv;
    bool pending = true;
    Queue commands;
    bool submit(Command c) {
        std::lock_guard guard(lock);
        if (!commands.push(std::move(c))) return false;
        cv.notify_one();
        return true;
    }
    void close() {
        std::lock_guard guard(lock);
        commands.close();
        pending = true;
        cv.notify_all();
    }
};
void follow(std::stop_token stop, Publish publish, std::shared_ptr<Inbox> inbox) noexcept;
}
