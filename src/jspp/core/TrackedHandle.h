#pragma once
#include "Concepts.h"
#include "EngineScope.h"
#include "Reference.h"

#include <functional>
#include <type_traits>

namespace jspp {

class Engine;

/**
 * @brief Base for handles that register with an Engine so the value they own
 *        is released safely when the engine dies.
 *
 * Lifecycle model:
 *
 * 1. Creation. A handle is constructed from a Local inside a live EngineScope
 *    and registers with that engine. Creation while the engine is being
 *    destroyed is not registered; such a handle relies on the contract that
 *    engine-owned handles do not outlive the Engine object.
 * 2. Association. engine_ mirrors registration: set while the handle is on
 *    the engine's tracked list, null otherwise. Registration is one-shot;
 *    later track calls are no-ops. getEngine() reflects only list membership:
 *    during engine destruction it keeps returning the engine until the walk
 *    reaches the handle, so it does not report a dying engine on its own.
 * 3. Reset. reset() drops the owned value; it does not unregister the
 *    handle, whose association lives until its own destruction or the engine
 *    destruction walk. The queue destination is computed per call from the
 *    association and passed to onReset() as a parameter: no per-call state
 *    lives on the handle, so onReset may return early, call deferOrRun any
 *    number of times, or destroy the handle. The engine destruction walk
 *    clears the association, passes itself as the destination, and touches
 *    the handle for nothing afterwards. While the engine is being destroyed
 *    the value moves onto the engine's deferred-release queue, which drains
 *    inside a live EngineScope after the walk has visited every handle, so a
 *    finalizer cascade cannot re-enter a handle whose call is still on the
 *    stack. Otherwise the value is released inline. reset() is idempotent:
 *    after it returns the handle holds no value, and later reset calls, the
 *    engine-destruction call and destruction are all no-ops. An association
 *    that was dropped before the call (by untrack or by the walk) resets
 *    inline with no destination.
 * 4. Destruction. The destructor unregisters the handle. A handle destroyed
 *    after its engine holds no value and no registration, so both steps are
 *    no-ops.
 *
 *    A subclass that keeps its cleanup in onReset() alone must call reset()
 *    at the start of its own destructor body: virtual dispatch during
 *    destruction resolves to the class whose destructor is running, so the
 *    base destructor can never reach the override, and a handle abandoned
 *    without reset() would leak its state. The preferred shape keeps the
 *    state in RAII members and leaves onReset() with the release reordering
 *    only, as TrackedScriptHandle does with its Global/Weak member.
 *
 * Threading: all calls follow the EngineScope serial-access convention. The
 * tracked list is mutated under it, and reset() enters it as needed while
 * the engine is alive.
 */
class ITrackedHandle {
    friend class Engine;

    ITrackedHandle* prev_   = nullptr;
    ITrackedHandle* next_   = nullptr;
    Engine*         engine_ = nullptr;

public:
    virtual ~ITrackedHandle();

    /**
     * @brief Drops the value this handle owns.
     *
     * Same semantics as a smart-pointer reset: the value goes through the
     * engine's safety path and the handle object stays alive and registered,
     * empty afterwards. Called by the engine destruction walk; the owner may
     * call it at any time to release early. Idempotent in every state:
     * inline while the engine is alive, queued while the engine is being
     * destroyed, no-op once the value is gone or the engine is dead.
     */
    void reset();

    // Engine currently associated with this handle; non-null while the handle
    // is registered on the engine's tracked list, nullptr once untracked by
    // its own destruction or the engine destruction flow. It does not report
    // a dying engine: during engine destruction it keeps returning the engine
    // until the walk unregisters the handle
    [[nodiscard]] Engine* getEngine() const;

protected:
    // Drops the owned value. queueEngine is the engine whose deferred-release
    // queue receives the value, or null for an inline release; the walk
    // passes itself, the public reset() derives it from the association
    virtual void onReset(Engine* queueEngine) = 0;

    // Runs fn inline when queueEngine is null, otherwise queues fn on
    // queueEngine's deferred-release queue. Stateless in the target,
    // callable any number of times within one onReset
    static void deferOrRun(Engine* queueEngine, std::function<void()>&& fn);

    // Registers with engine. Registration happens once; later calls are
    // no-ops. Refused while the engine is being destroyed, leaving engine_
    // null so later untrack and reset skip on it
    void track(Engine* engine);

    // Unregisters and drops the association, idempotently
    void untrack();
};


template <typename T>
class TrackedScriptHandle final : public ITrackedHandle {
    using trait = concepts::HandleTraits<std::remove_cvref_t<T>>;
    static_assert(
        trait::is_global || trait::is_weak,
        "TrackedScriptHandle must be instantiated with a Global or Weak handle type"
    );

    using type       = typename trait::type; // Global<T> or Weak<T>
    using value_type = typename trait::value_type;

    T handle_;

public:
    explicit TrackedScriptHandle(Local<value_type> const& handle) {
        handle_.reset(handle);
        if (auto engine = handle_.engine()) {
            this->track(engine);
        }
    }

    void onReset(Engine* queueEngine) override {
        if (handle_.isEmpty()) {
            return;
        }
        if (queueEngine != nullptr) {
            // Global/Weak are move-only; wrap them in a shared_ptr to form a
            // copyable closure
            deferOrRun(queueEngine, [g = std::make_shared<type>(std::move(handle_))] { g->reset(); });
            return;
        }
        // The inline reset takes the scope itself: on V8 the handle's bare
        // reset() is callable from weak-callback contexts where a full scope
        // is forbidden, so the scope belongs to the caller side, where the
        // engine is known alive; a nested scope for the same engine does not
        // re-enter
        if (Engine* engine = getEngine()) {
            EngineScope scope{engine};
            handle_.reset();
            return;
        }
        handle_.reset();
    }

    // Raw access to the owned handle. Reading is unrestricted; dropping the
    // value should go through reset(), which stays safe while the engine is
    // being destroyed
    [[nodiscard]] T& handle() { return handle_; }

    [[nodiscard]] T& get() { return handle_; }

    template <typename U = T>
    [[nodiscard]] static std::shared_ptr<TrackedScriptHandle<U>> create(Local<value_type> const& local) {
        return std::make_shared<TrackedScriptHandle<U>>(local);
    }
};

template <concepts::WrapType T>
using TrackedGlobal = TrackedScriptHandle<Global<T>>;

template <concepts::WrapType T>
using TrackedWeak = TrackedScriptHandle<Weak<T>>;

} // namespace jspp
