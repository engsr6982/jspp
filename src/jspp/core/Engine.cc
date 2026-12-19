#include "Engine.h"

#include "EngineScope.h"
#include "Exception.h"
#include "InstancePayload.h"
#include "MetaInfo.h"
#include "Reference.h"
#include "TrackedHandle.h"
#include "Utils.h"
#include "Value.h"
#include "jspp/core/Trampoline.h"

#include <cassert>
#include <fstream>
#include <ranges>
#include <utility>


namespace jspp {

Engine::~Engine() {
    if (isDestroying()) return;
    isDestroying_ = true;

    {
        EngineScope scope(this);

        // User data tears down inside the live scope, so engine-touching
        // destructors follow the serial-access convention
        if (userData_) userData_.reset();

        while (trackedHead_) {
            ITrackedHandle* current = trackedHead_;
            trackedHead_            = current->next_;
            if (trackedHead_) trackedHead_->prev_ = nullptr;
            current->prev_ = current->next_ = nullptr;
            // The association is dropped and the queue destination passed as
            // a parameter before onRelease runs, and the node is not touched
            // afterwards: an onRelease that deletes the handle must not turn
            // the walk into a write to freed memory
            current->engine_ = nullptr;
            current->onRelease(this);
        }

        // Run the deferred releases inside the live EngineScope: the JS values
        // are freed here, and any cascaded handle destruction skips untrack
        // against the already-cleared engine pointer
        auto deferred = std::move(deferredHandleReleases_);
        for (auto& fn : deferred) {
            fn();
        }

        registeredClasses_.clear();
        registeredEnums_.clear();
        registeredModule_.clear();
    }
    auto tryDispose = []<typename T>(T* t) {
        if constexpr (requires { t->dispose(); }) {
            t->dispose();
        }
    };
    tryDispose(this);
}

void Engine::setData(std::shared_ptr<void> data) { userData_ = std::move(data); }

bool Engine::isDestroying() const { return isDestroying_; }

Local<Value> Engine::evalScript(Local<String> const& code) { return evalScript(code, String::newString("<eval>")); }
Local<Value> Engine::evalModule(Local<String> const& code) { return evalModule(code, String::newString("<eval>")); }


Local<Value> Engine::loadFile(std::filesystem::path const& path) {
    if (isDestroying()) return {};
    if (!std::filesystem::exists(path)) {
        throw Exception("File not found: " + path.string());
    }
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        throw Exception("Failed to open file: " + path.string());
    }
    std::string code((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return evalModule(String::newString(code), String::newString(path.string()));
}

Local<Object> Engine::loadModule(std::filesystem::path const& path) {
    if (isDestroying()) {
        throw Exception("engine is destroying");
    }
    if (!std::filesystem::exists(path)) {
        throw Exception("File not found: " + path.string());
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        throw Exception("Failed to open file: " + path.string());
    }
    std::string code((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

    // Use a file:// URL as the module name: it is the module cache key, the base
    // for resolving relative imports, and the value of import.meta.url.
    std::error_code err;
    auto            full = std::filesystem::weakly_canonical(path, err);
    if (err) {
        full = std::filesystem::absolute(path, err);
    }
    auto url = full.generic_string();
    if (!url.starts_with('/')) {
        url.insert(url.begin(), '/');
    }
    return evalModuleNamespace(String::newString(code), String::newString("file://" + url));
}

Local<Value> Engine::registerClass(ClassMeta const& meta) {
    auto ctor = performRegisterClass(meta);
    namespace_utils::mountNamespace(globalThis(), meta.name_, ctor);
    return ctor;
}

Local<Object> Engine::registerEnum(EnumMeta const& meta) {
    auto obj = performRegisterEnum(meta);
    namespace_utils::mountNamespace(globalThis(), meta.name_, obj);
    return obj;
}

ClassMeta const* Engine::getClassMeta(std::type_index typeId) const {
    auto iter = instanceClassMapping.find(typeId);
    if (iter == instanceClassMapping.end()) return nullptr;
    return iter->second;
}
ClassMeta const* Engine::getClassMeta(std::string const& name) const {
    auto iter = registeredClasses_.find(name);
    if (iter == registeredClasses_.end()) return nullptr;
    return iter->second;
}
EnumMeta const* Engine::getEnumMeta(std::string const& name) const {
    auto iter = registeredEnums_.find(name);
    if (iter == registeredEnums_.end()) return nullptr;
    return iter->second;
}
ModuleMeta const* Engine::getModuleMeta(std::string const& name) const {
    auto iter = registeredModule_.find(name);
    if (iter == registeredModule_.end()) return nullptr;
    return iter->second;
}

void Engine::indexModuleClasses(ModuleMeta const& meta) {
    for (auto* c : meta.classes_) {
        // First export wins if the same class is exported by multiple modules
        unboundModuleClasses.emplace(c->typeId_, c);
    }
}

ClassMeta const* Engine::ensureClassBound(std::type_index typeId) {
    // Fast path: already bound in this engine
    if (auto* bound = getClassMeta(typeId)) {
        return bound;
    }

    auto iter = unboundModuleClasses.find(typeId);
    if (iter == unboundModuleClasses.end()) {
        return nullptr;
    }
    auto* meta = iter->second;

    if (!meta->hasConstructor()) {
        // Static classes are not instance-convertible
        return nullptr;
    }

    // performRegisterClass requires the base class to be bound first
    if (meta->base_ != nullptr) {
        ensureClassBound(meta->base_->typeId_);
    }

    performRegisterClass(*meta);
    return getClassMeta(typeId);
}

void Engine::initClassTrampoline(InstancePayload* payload, Local<Object> thiz) {
    auto& holder     = payload->getHolder();
    auto* trampoline = holder.get_trampoline();
    if (trampoline == nullptr) {
        return;
    }
    // Only the first wrapper binds the instance. A later wrapper would leave the instance reading a
    // collected object.
    if (trampoline->link_ != nullptr) {
        return;
    }
    trampoline->object_     = TrackedWeak<Object>::create(std::move(thiz));
    auto link               = std::make_shared<TrampolineLink>();
    link->tramp             = trampoline;
    link->holder            = &holder;
    trampoline->link_       = link;
    holder.trampolineLink() = std::move(link);
}

void Engine::addTrackedHandle(ITrackedHandle* handle) {
    if (isDestroying_) return;
    // A node already on the list is either linked through prev_/next_ or is
    // the sole list node matching trackedHead_; both forms are rejected
    if (handle->prev_ != nullptr || handle->next_ != nullptr || handle == trackedHead_) return;
    handle->next_ = trackedHead_;
    if (trackedHead_) trackedHead_->prev_ = handle;
    trackedHead_ = handle;
}
void Engine::removeTrackedHandle(ITrackedHandle* handle) {
    if (handle->prev_) handle->prev_->next_ = handle->next_;
    if (handle->next_) handle->next_->prev_ = handle->prev_;
    if (handle == trackedHead_) trackedHead_ = handle->next_;
    handle->prev_ = handle->next_ = nullptr;
}

void Engine::deferHandleRelease(std::function<void()>&& fn) { deferredHandleReleases_.push_back(std::move(fn)); }


} // namespace jspp