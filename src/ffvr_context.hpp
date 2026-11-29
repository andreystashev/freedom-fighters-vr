#pragma once
#include <cstdint>
namespace ffvr {
enum class ContextMode { Auto, Menu, Gameplay };
// Native camera availability is observed independently of host context. This
// avoids the old circular dependency: Menu never published a Gameplay request.
class ContextPolicy {
    bool seen = false, ready = false, waitForLoss = false;
    std::uint32_t began = 0;

  public:
    ContextMode mode = ContextMode::Auto;
    bool Update(bool candidate, std::uint32_t now) {
        if (mode != ContextMode::Auto)
            return mode == ContextMode::Gameplay;
        if (waitForLoss) {
            if (!candidate)
                waitForLoss = false;
            seen = ready = false;
            return false;
        }
        if (!candidate) {
            seen = ready = false;
            return false;
        }
        if (!seen) {
            seen = true;
            began = now;
        }
        if (now - began >= 200)
            ready = true;
        return ready;
    }
    void Toggle(bool gameplay) {
        mode = gameplay ? ContextMode::Menu : ContextMode::Gameplay;
        seen = ready = false;
        waitForLoss = false;
    }
    void Pause() {
        if (mode == ContextMode::Auto)
            waitForLoss = true;
        else
            mode = ContextMode::Menu;
        seen = ready = false;
    }
};
} // namespace ffvr
