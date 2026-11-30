#include "Trampoline.h"
#include "Reference.h"
#include "Value.h"
#include "jspp/core/Engine.h"
#include "jspp/core/ValueHelper.h"

namespace jspp {

enable_trampoline::~enable_trampoline() {
    // Releases the strong reference taken at the ownership transfer while the
    // engine is alive. After the engine is gone the destruction flow has
    // cleared the handle's engine pointer, so both untrack and the handle
    // release skip on null.
    pinned_.reset();
}

Engine* enable_trampoline::getEngine() const {
    // Reads the engine pointer through the tracked handle; returns nullptr
    // once the engine destruction flow clears the handle field
    return object_ ? object_->getEngine() : nullptr;
}

void enable_trampoline::pinScript() {
    if (pinned_ != nullptr || object_ == nullptr || object_->handle().isEmpty()) {
        return;
    }
    // The call site sits inside a binding invocation: engine and scope are
    // both live.
    pinned_ = TrackedGlobal<Object>::create(object_->handle().get());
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