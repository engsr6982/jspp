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
    // The engine destruction flow clears engine_, so a handle destroyed after
    // the engine skips here on null
    if (engine_ != nullptr) {
        engine_->removeTrackedHandle(this);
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