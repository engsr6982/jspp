#include "TrackedHandle.h"

#include "Engine.h"
#include "EngineScope.h"

namespace jspp {


ITrackedHandle::~ITrackedHandle() { untrack(); }

void ITrackedHandle::release() {
    // The destination is computed per call and passed on the stack; nothing
    // is staged on the handle, so an onRelease that returns early or destroys
    // the handle leaves nothing to clean up
    Engine* queueEngine = nullptr;
    if (engine_ != nullptr && engine_->isDestroying()) {
        queueEngine = engine_;
    }
    onRelease(queueEngine);
}

void ITrackedHandle::track(Engine* engine) {
    // Registration happens once; later calls are no-ops. Do not register
    // during engine destruction: a handle destroyed after the engine skips
    // untrack by checking engine_ for null
    if (engine == nullptr || engine_ != nullptr || engine->isDestroying()) {
        return;
    }
    // List mutation follows the serial-access convention; a nested
    // EngineScope for the same engine does not re-enter
    EngineScope scope{engine};
    engine_ = engine;
    engine->addTrackedHandle(this);
}

Engine* ITrackedHandle::getEngine() const { return engine_; }

void ITrackedHandle::untrack() {
    if (engine_ == nullptr) {
        return;
    }
    // During engine destruction the destroying thread owns the engine by the
    // serial-access convention; no scope is entered here and the walk
    // serializes the list itself
    if (engine_->isDestroying()) {
        engine_->removeTrackedHandle(this);
        engine_ = nullptr;
        return;
    }
    EngineScope scope{engine_};
    engine_->removeTrackedHandle(this);
    engine_ = nullptr;
}

void ITrackedHandle::deferOrRun(Engine* queueEngine, std::function<void()>&& fn) {
    // The queue drains inside a live EngineScope after the destruction walk;
    // with no queue engine fn runs inline
    if (queueEngine != nullptr) {
        queueEngine->deferHandleRelease(std::move(fn));
        return;
    }
    fn();
}

} // namespace jspp
