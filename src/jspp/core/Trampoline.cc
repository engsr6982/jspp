#include "Trampoline.h"
#include "NativeInstance.h"
#include "Reference.h"
#include "Value.h"
#include "jspp/core/Engine.h"
#include "jspp/core/ValueHelper.h"

namespace jspp {

void NativeInstance::unlinkTrampoline() noexcept {
    // This fixture is being destroyed, so the instance loses its script wrapper. The object itself
    // may still be alive under C++ ownership.
    if (trampolineLink_ == nullptr) {
        return;
    }
    if (auto* tramp = trampolineLink_->tramp) {
        tramp->resetScriptThis();
    }
    trampolineLink_->tramp  = nullptr;
    trampolineLink_->holder = nullptr;
}

void enable_trampoline::resetScriptThis() noexcept {
    object_.reset();
    link_.reset();
}

enable_trampoline::~enable_trampoline() {
    // Tell the fixture that the object is going away before anything is released, so the wrapper
    // rejects further access instead of reading a destroyed object. When the fixture died first the
    // link is already empty, which also avoids a virtual call into a fixture mid-destruction.
    if (link_) {
        link_->tramp = nullptr;
        if (auto* holder = link_->holder) {
            holder->invalidate();
            link_->holder = nullptr;
        }
        link_.reset();
    }
    // Releases the strong handle taken at the ownership transfer while the engine is alive. After
    // the engine is gone the handle carries no engine pointer, so both the untrack call and the
    // release are no-ops. Dropping it last keeps a re-entrant finalizer from reaching an object
    // whose destructor body is still running.
    pinned_.reset();
}

Engine* enable_trampoline::getEngine() const {
    // Reads the engine pointer through the tracked handle; returns nullptr
    // once the engine destruction flow clears the handle field
    return object_ ? object_->getEngine() : nullptr;
}

std::shared_ptr<TrackedGlobal<Object>> enable_trampoline::getThisGlobal() {
    if (object_ == nullptr) {
        return nullptr;
    }
    // A handle created during engine destruction cannot join the tracked-handle list, and its release
    // would run against a dying runtime.
    auto* engine = object_->getEngine();
    if (engine == nullptr || engine->isDestroying() || object_->handle().isEmpty()) {
        return nullptr;
    }
    // The call site sits inside a binding invocation: engine and scope are
    // both live.
    return TrackedGlobal<Object>::create(object_->handle().get());
}

void enable_trampoline::pinScriptThis() {
    if (pinned_ != nullptr) {
        return;
    }
    pinned_ = getThisGlobal();
}

Local<Value> enable_trampoline::getThis() const {
    if (!object_ || object_->getEngine() == nullptr || object_->handle().isEmpty()) {
        return {};
    }
    return object_->handle().get();
}

thread_local decltype(TrampolineGuard::gTrampolineStack) TrampolineGuard::gTrampolineStack = nullptr;

TrampolineGuard::TrampolineGuard(const void* o, const void* m) {
    // 向上遍历栈，检查 [同一个对象] 的 [同一个方法] 是否已经在调用中
    for (auto* p = gTrampolineStack; p; p = p->prev) {
        if (p->obj == o && p->methodId == m) {
            is_recursive = true;
            return;
        }
    }
    // 入栈
    frame            = {o, m, gTrampolineStack};
    gTrampolineStack = &frame;
}
TrampolineGuard::~TrampolineGuard() {
    if (!is_recursive) {
        gTrampolineStack = frame.prev;
    }
}

} // namespace jspp