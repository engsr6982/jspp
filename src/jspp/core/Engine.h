#pragma once
#include "Fwd.h"
#include "jspp/Macro.h"

#include <filesystem>
#include <functional>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include "jspp-backend/traits/TraitEngine.h"

namespace jspp {
struct ModuleMeta;
}
namespace jspp {

struct ClassMeta; // forward declaration
struct EnumMeta;
class ITrackedHandle;

using BackendEngineImpl = internal::ImplType<Engine>::type;

class Engine final : public BackendEngineImpl {
public:
    JSPP_DISABLE_COPY(Engine);

    using BackendEngineImpl::BackendEngineImpl;

    ~Engine();

    // Engine(Engine&&) noexcept            = default;
    // Engine& operator=(Engine&&) noexcept = default;

    void setData(std::shared_ptr<void> data);

    template <typename T>
    [[nodiscard]] inline std::shared_ptr<T> getData() const {
        return std::static_pointer_cast<T>(userData_);
    }

    [[nodiscard]] bool isDestroying() const;

    /**
     * Evaluate a script.
     * @note V8 backend: the completion value is stored as a handle in the
     *       current HandleScope, and dropping the returned Local does not
     *       clear that slot. A script whose completion value is a heap object
     *       (e.g. `holder = new X();`) keeps that object reachable until the
     *       enclosing EngineScope ends. When GC behavior matters, end the
     *       script with a neutral completion value (an IIFE, or `; 0`).
     */
    Local<Value> evalScript(Local<String> const& code);

    /**
     * Evaluate an ES module.
     * @return The evaluation result. A module evaluates to a promise which resolves to its
     *         module namespace, so this is NOT the namespace object; use evalModuleNamespace()
     *         when the namespace is needed.
     * @note This interface is not available in the Addon scenario or under NoModuleLoader.
     */
    Local<Value> evalModule(Local<String> const& code);

    /**
     * Load an ES module from a file and evaluate it.
     * @return The evaluation result. A module evaluates to a promise which resolves to its
     *         module namespace, so this is NOT the namespace object; use loadModule() when
     *         the namespace is needed.
     * @note This interface is not available in the Addon scenario or under NoModuleLoader.
     */
    Local<Value> loadFile(std::filesystem::path const& path);

    /**
     * Load an ES module and return its module namespace object
     * (the same object as `import * as ns from ...` in JS).
     * @note Throws if the module does not finish evaluating synchronously (e.g. top-level await).
     * @note This interface is not available in the Addon scenario or under NoModuleLoader.
     */
    Local<Object> loadModule(std::filesystem::path const& path);

    Local<Value> evalScript(Local<String> const& code, Local<String> const& source);

    /** @note This interface is not available in the Addon scenario or under NoModuleLoader.*/
    Local<Value> evalModule(Local<String> const& code, Local<String> const& source);

    /**
     * Evaluate an ES module and return its module namespace object.
     * @note Throws if the module does not finish evaluating synchronously (e.g. top-level await).
     * @note This interface is not available in the Addon scenario or under NoModuleLoader.
     */
    Local<Object> evalModuleNamespace(Local<String> const& code, Local<String> const& source);

    void gc();

    [[nodiscard]] Local<Object> globalThis() const;

    /**
     * Register a class to globalThis
     * @note Supports namespace separation, with the delimiter being '.'
     * @return if the class is static class, return object, else return class constructor
     */
    Local<Value> registerClass(ClassMeta const& meta);

    /**
     * Register an enum to globalThis.
     * @note Supports namespace separation, with the delimiter being '.'
     */
    Local<Object> registerEnum(EnumMeta const& meta);

    /**
     * Register a native module
     * @param meta the module meta
     * @note This interface is not available in the Addon scenario or under NoModuleLoader.
     */
    void registerModule(ModuleMeta const& meta);

    Local<Value> performRegisterClass(ClassMeta const& meta);

    Local<Object> performRegisterEnum(EnumMeta const& meta);

    /**
     * Get metadata of the registered instance class
     * @note If it is a static class, always return nullptr (e.g. defClass<void>)
     */
    [[nodiscard]] ClassMeta const* getClassMeta(std::type_index typeId) const;

    /** Obtain registered resource metadata */
    [[nodiscard]] ClassMeta const*  getClassMeta(std::string const& name) const;
    [[nodiscard]] EnumMeta const*   getEnumMeta(std::string const& name) const;
    [[nodiscard]] ModuleMeta const* getModuleMeta(std::string const& name) const;

    /**
     * Ensure the instance-class definition for `typeId` is bound into this engine: resolve
     * it from the modules registered into this engine, bind the base class chain first,
     * then bind the class itself via performRegisterClass.
     * @return the bound class meta, or nullptr if no registered module exports this type
     *         or the definition is a static class
     * @throw the same errors as performRegisterClass if the class graph is inconsistent
     *        (e.g. the base class definition is not registered in any module)
     * @note Module metas must outlive the engine, same contract as registerModule.
     *       Repeated calls on an already-bound class return without re-registering.
     */
    [[nodiscard]] ClassMeta const* ensureClassBound(std::type_index typeId);

    Local<Object> newInstance(ClassMeta const& meta, std::unique_ptr<NativeInstance>&& instance);

    /**
     * @brief ECMA `instanceof` semantics, identical to script-side
     *        `obj instanceof C`: honors Symbol.hasInstance and proxy
     *        prototype traps on every backend.
     * @note  May execute user JS; trap exceptions propagate as jspp::Exception.
     */
    [[nodiscard]] bool isInstanceOf(Local<Object> const& obj, ClassMeta const& meta) const;

    [[nodiscard]] InstancePayload* getInstancePayload(Local<Object> const& obj) const;

    [[nodiscard]] bool trySetReferenceInternal(Local<Object> const& parentObj, Local<Object> const& subObj);

private:
    void initClassTrampoline(InstancePayload const* payload, Local<Object> thiz);

    void addTrackedHandle(ITrackedHandle* handle);
    void removeTrackedHandle(ITrackedHandle* handle);

    // Stashes JS values pending release during engine destruction; they are
    // released together inside a live EngineScope. Releasing them directly in
    // the callback could cascade-destroy the handle the callback is currently
    // processing, so they are queued and run later.
    void deferHandleRelease(std::function<void()>&& fn);

    /** Index class definitions of a registered module for type-based lazy binding */
    void indexModuleClasses(ModuleMeta const& meta);

    friend BackendEngineImpl;

    friend EngineScope;
    friend ExitEngineScope;
    friend StackFrameScope;
    friend Exception;
    friend class ITrackedHandle;
    friend class enable_trampoline;

    template <typename>
    friend class Global;
    template <typename>
    friend class Weak;
    template <typename>
    friend class Local;

    std::shared_ptr<void> userData_{nullptr};

    bool isDestroying_{false};

    ITrackedHandle* trackedHead_{nullptr};

    // Handle-release callbacks stashed during engine destruction, executed in
    // a live scope after the tracked-handle loop
    std::vector<std::function<void()>> deferredHandleReleases_;

    std::unordered_map<std::string, ClassMeta const*>  registeredClasses_;
    std::unordered_map<std::string, EnumMeta const*>   registeredEnums_;
    std::unordered_map<std::string, ModuleMeta const*> registeredModule_{}; // lazy load

    std::unordered_map<std::type_index, ClassMeta const*> instanceClassMapping;

    /** type -> definition of module classes not yet bound into this engine;
        entries are retired on binding, so this stays disjoint from instanceClassMapping */
    std::unordered_map<std::type_index, ClassMeta const*> unboundModuleClasses;
};


} // namespace jspp