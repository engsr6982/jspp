#include "jspp/core/Engine.h"
#include "jspp/core/Reference.h"
#include "jspp/core/Trampoline.h"
#include "jspp/core/Value.h"
#include "jspp/core/ValueHelper.h"


namespace jspp {

Local<Value> enable_trampoline::getOverride(Local<String> const& methodName) const {
    auto* engine = object_ ? object_->getEngine() : nullptr;
    if (engine == nullptr || object_->handle().isEmpty()) {
        return {};
    }
    auto This = object_->handle().get();

    auto overrideFunc = This->get(methodName);
    if (overrideFunc->isFunction()) {
        auto func = overrideFunc->asFunction();

        auto ctx = engine->context();
        auto tag = engine->nativeFunctionTag_.Get(engine->isolate_);

        auto v8Func = ValueHelper::unwrap(func).As<v8::Function>();
        if (v8Func->HasPrivate(ctx, tag).FromMaybe(false)) {
            return {}; // the method carries nativeFunctionTag_: a native method, not overridden by the script
        }
        return func;
    }
    return {};
}

} // namespace jspp