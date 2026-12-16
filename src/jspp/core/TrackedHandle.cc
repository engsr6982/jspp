#include "TrackedHandle.h"

#include "Engine.h"

namespace jspp {


ITrackedHandle::~ITrackedHandle() { untrack(); }

void ITrackedHandle::track(Engine* engine) {
    // Do not register during engine destruction: a handle destroyed after the
    // engine skips untrack by checking engine_ for null
    if (engine != nullptr && !engine->isDestroying()) {
        engine_ = engine;
        engine->addTrackedHandle(this);
    }
}

Engine* ITrackedHandle::getEngine() const { return engine_; }

void ITrackedHandle::untrack() {
    // Clearing engine_ keeps untrack idempotent on its own guard: a repeated
    // call, or a call after the engine destruction flow already cleared it,
    // skips on null and getEngine() no longer reports a dropped association
    if (engine_ != nullptr) {
        engine_->removeTrackedHandle(this);
        engine_ = nullptr;
    }
}

void ITrackedHandle::deferOwnRelease(std::function<void()>&& fn) {
    if (engine_ != nullptr) {
        engine_->deferHandleRelease(std::move(fn));
        return;
    }
    fn();
}

} // namespace jspp