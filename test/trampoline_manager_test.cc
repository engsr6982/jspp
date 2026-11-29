// Trampoline + std::unique_ptr ownership-transfer test suite.
//
// Scenario under test: a bound trampoline class lets script subclasses
// implement a C++ abstract interface. A native manager takes ownership
// through std::unique_ptr<AbstractFoo>, stores instances in a hash table
// keyed by uid, dispatches the abstract interface asynchronously (a worker
// thread in these tests) and releases instances only through an explicit
// stop(uid) call.
//
// Case groups:
// 1. Ownership transfer and asynchronous dispatch through the trampoline.
// 2. stop(uid) release semantics, including double-free resistance.
// 3. Post-transfer access rules: the expired holder rejects native unwrap
//    and repeated ownership transfer, while plain script methods keep
//    working.
// 4. Ownership-transfer guards: holders that are not a unique_ptr
//    (shared_ptr, non-owning reference, const) are rejected, and a
//    registration that misses implements<AbstractFoo>() fails the cast
//    instead of producing a mis-cast pointer. The missing-implements
//    scenario runs in a child process because the scenario leaves an
//    untransferred trampoline alive at engine destruction (see group 7).
// 5. Self-destruction from inside an override: the trampoline macro returns
//    through the override path without touching the instance afterwards, so a
//    synchronous release inside the override unwinds cleanly and the deferred
//    API additionally keeps the pointer valid for the C++ caller. The
//    base-class fallback only runs for a missing override, which is also
//    pinned here.
// 6. Garbage collection interaction. After the ownership transfer the
//    trampoline pins the script object with a strong reference on both
//    backends, so a manager-held instance keeps the script implementation
//    alive even when the script drops its own reference. Ownership that
//    stays with the script is pinned separately: the script object's gc
//    lifetime is the native instance's lifetime, and fixes to the
//    engine-invalidation defects must not change that mode.
// 7. Engine-destruction ordering. A C++-owned manager outliving the engine
//    must stay safe: the destruction loop clears each tracked handle's
//    engine pointer, the late untrack skips against the null pointer, and
//    the trampoline reads its engine through the handle and skips the script
//    lookup, falling through to the base-class fallback or the pure-virtual
//    exception. The tracked-handle loop defers the JS-value release to a
//    surviving scope so the finalizer cascade cannot re-enter the handle
//    being processed. Each scenario runs in a child process: the child
//    carries the scenario, the parent spawns it and asserts a clean exit.

#include "catch2/catch_test_macros.hpp"
#include "jspp/Jspp.h"
#include "jspp/binding/BindingUtils.h"
#include "jspp/binding/MetaBuilder.h"
#include "jspp/binding/TypeConverter.h"
#include "jspp/core/Engine.h"
#include "jspp/core/EngineScope.h"
#include "jspp/core/Exception.h"
#include "jspp/core/Reference.h"
#include "jspp/core/TrackedHandle.h"
#include "jspp/core/Trampoline.h"
#include "jspp/core/Value.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>

JSPP_WARNING_GUARD_BEGIN
#include <windows.h>
JSPP_WARNING_GUARD_END
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

#ifdef JSPP_BACKEND_V8
#include "v8-object.h"
#endif


// ===========================================================================
// Test classes
// ===========================================================================

// Abstract interface implemented by script subclasses. The virtual destructor
// is required: after the ownership transfer the manager deletes instances
// through an AbstractFoo*.
class AbstractFoo {
public:
    virtual ~AbstractFoo() = default;

    virtual void        onTick(int tick) = 0;
    virtual std::string describe() const = 0;

    // Non-pure virtual with a real base implementation: after the script
    // override returns, the trampoline macro falls back to this method. The
    // member write is what turns a mid-call destruction of the instance into
    // a detectable use-after-free under address sanitizer.
    virtual void onStop() {
        ++s_base_on_stop;
        stopped_ = true;
    }

    bool stopped_ = false;

    inline static int s_base_on_stop = 0;
};

// Trampoline bridging C++ virtual calls to script overrides. An unimplemented
// override throws, matching the pure virtual fallback semantics.
class FooTrampoline : public AbstractFoo, public jspp::enable_trampoline {
public:
    FooTrampoline() = default;

    ~FooTrampoline() override { ++s_destroyed; }

    void onTick(int tick) override {
        JSPP_OVERRIDE_PURE(void, AbstractFoo, "onTick", onTick, tick);
    }

    std::string describe() const override {
        JSPP_OVERRIDE_PURE(std::string, AbstractFoo, "describe", describe);
    }

    void onStop() override {
        JSPP_OVERRIDE(void, AbstractFoo, "onStop", onStop);
    }

    // Observation hook for the engine-destruction probes. The base members
    // are protected, so the probe runs inside the trampoline's own access.
    // The hook only reads the stored pointer value and never dereferences it.
    bool enginePointerRetained() const { return getEngine() != nullptr; }

    inline static int s_destroyed = 0;

    static void resetCounters() { s_destroyed = 0; }
};

// Manager mirroring the audited lifecycle: start transfers ownership into a
// hash table keyed by uid, dispatch calls the abstract interface, and only
// stop(uid) releases the instance. peek() is a test-only accessor for the
// engine-destruction probes; it is intentionally not bound to script.
class FooManager {
public:
    FooManager() = default;

    JSPP_DISABLE_COPY(FooManager)

    int start(std::unique_ptr<AbstractFoo> foo) {
        int const uid = nextUid_++;
        foos_.emplace(uid, std::move(foo));
        return uid;
    }

    bool stop(int uid) { return foos_.erase(uid) != 0; }

    // Triggers the abstract onStop() of the stored instance. The script
    // override may call stop() or stopDeferred() synchronously from inside
    // that call, which invalidates the iterator; the raw pointer is read
    // before the call and the iterator is never used afterwards.
    bool requestStop(int uid) {
        auto it = foos_.find(uid);
        if (it == foos_.end()) return false;
        AbstractFoo* foo = it->second.get();
        foo->onStop();
        return true;
    }

    // Moves the instance out of the table without destroying it, so an
    // override can release its own slot mid-call while the trampoline frame
    // is still running. drainDeferred() performs the actual destruction.
    bool stopDeferred(int uid) {
        auto it = foos_.find(uid);
        if (it == foos_.end()) return false;
        pending_.push_back(std::move(it->second));
        foos_.erase(it);
        return true;
    }

    void drainDeferred() { pending_.clear(); }

    bool hasDeferred() const { return !pending_.empty(); }

    bool has(int uid) const { return foos_.contains(uid); }

    bool dispatch(int uid, int tick) {
        auto it = foos_.find(uid);
        if (it == foos_.end()) return false;
        it->second->onTick(tick);
        return true;
    }

    std::string describeUid(int uid) {
        auto it = foos_.find(uid);
        if (it == foos_.end()) return {};
        return it->second->describe();
    }

    AbstractFoo* peek(int uid) const {
        auto it = foos_.find(uid);
        return it == foos_.end() ? nullptr : it->second.get();
    }

private:
    std::unordered_map<int, std::unique_ptr<AbstractFoo>> foos_;
    std::vector<std::unique_ptr<AbstractFoo>>             pending_;
    int                                                   nextUid_ = 1;
};

// Plain C++ implementation of the interface, without the trampoline base.
// Used for the const-transfer guard: the trampoline base cannot be wrapped
// as a const instance at all (PointerNativeInstance::get_trampoline does not
// compile for const element types), so the const guard is pinned through a
// native implementation.
class NativeFoo : public AbstractFoo {
public:
    void        onTick(int /* tick */) override {}
    std::string describe() const override { return {}; }
    void        onStop() override { ++s_base_on_stop; }
};

// Tracked-handle probe: verifies that the tracked-handle association runs its
// engine-destruction callback, without touching any engine API afterwards.
class TestTrackedHandle final : public jspp::ITrackedHandle {
public:
    void onEngineDestroy() override { notified = true; }

    void attach(jspp::Engine* engine) { track(engine); }

    bool notified = false;
};


// ===========================================================================
// Metas (file-level static: metas are stored by address)
// ===========================================================================

static auto const kFooMeta = jspp::binding::defClass<FooTrampoline>("AbstractFoo")
                                 .ctor<>()
                                 .implements<AbstractFoo>()
                                 .method("onTick", &FooTrampoline::onTick)
                                 .method("describe", &FooTrampoline::describe)
                                 .method("onStop", &FooTrampoline::onStop)
                                 .build();

// Registration without implements<AbstractFoo>(): the most common
// configuration mistake. start() must reject instances of this class instead
// of producing a mis-cast pointer.
static auto const kBareFooMeta = jspp::binding::defClass<FooTrampoline>("BareFoo")
                                     .ctor<>()
                                     .method("onTick", &FooTrampoline::onTick)
                                     .method("describe", &FooTrampoline::describe)
                                     .method("onStop", &FooTrampoline::onStop)
                                     .build();

// Native implementation registered with the interface cast path; instances
// are handed to start() as const references in the const-transfer guard case.
static auto const kNativeFooMeta = jspp::binding::defClass<NativeFoo>("NativeFoo")
                                       .ctor(nullptr)
                                       .implements<AbstractFoo>()
                                       .build();

static auto const kManagerMeta = jspp::binding::defClass<FooManager>("FooManager")
                                     .ctor<>()
                                     .method("start", &FooManager::start)
                                     .method("stop", &FooManager::stop)
                                     .method("stopDeferred", &FooManager::stopDeferred)
                                     .method("has", &FooManager::has)
                                     .method("dispatch", &FooManager::dispatch)
                                     .build();


// ===========================================================================
// Helpers
// ===========================================================================

namespace {

struct TrampolineManagerFixture {
    std::unique_ptr<jspp::Engine> engine;
    TrampolineManagerFixture() { engine = std::make_unique<jspp::Engine>(); }
};

void registerAll(jspp::Engine& engine) {
    engine.registerClass(kFooMeta);
    engine.registerClass(kManagerMeta);
}

// Mounts a non-owning wrapper of a C++-owned manager into globalThis so both
// worlds operate on the same manager object.
void mountManager(jspp::Engine& engine, FooManager& manager) {
    engine.globalThis().set(
        jspp::String::newString("openManager"), //
        jspp::Function::newFunction(jspp::binding::cpp_func(
            [&manager]() -> FooManager& { return manager; }, //
            jspp::binding::ReturnValuePolicy::kReference
        ))
    );
}

void runFullGc(jspp::Engine& engine, int attempts = 12) {
    for (int i = 0; i < attempts; ++i) {
        engine.gc();
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
}

std::string evalStr(jspp::Engine& engine, std::string const& expr) {
    return engine.evalScript(jspp::String::newString(expr)).asString().getValue();
}

// Script fixture shared by the cases: defines the script subclass, wires the
// C++-owned manager into globalThis, starts two instances and keeps the
// script references alive in globalThis.
constexpr char const* kScriptSetup = R"(
    globalThis.manager = openManager();
    class MyFoo extends AbstractFoo {
        constructor(tag) {
            super();
            this.tag = tag;
        }
        onTick(tick) { globalThis.tickLog.push(this.tag + ':' + tick); }
        describe() { return this.tag + '-desc'; }
        customInfo() { return 'custom-' + this.tag; }
    }
    globalThis.tickLog = [];
)";

std::string selfExePath() {
    // Resolve the current executable independent of the working directory and
    // the build layout (single/multi-config generators, with/without the
    // .exe suffix).
#if defined(_WIN32)
    char buffer[MAX_PATH];
    if (GetModuleFileNameA(nullptr, buffer, MAX_PATH) > 0) {
        return buffer;
    }
#elif defined(__APPLE__)
    uint32_t    size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) == 0) {
        // The buffer holds a C string including the terminating NUL; build
        // from c_str() so the embedded NUL does not stay inside the string
        // (it would truncate any later shell command built from the path).
        return std::string(buffer.c_str());
    }
#else
    char buffer[4096];
    auto len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (len > 0) {
        buffer[len] = '\0';
        return buffer;
    }
#endif
    // Fallback for platforms without the APIs above.
    for (auto const* rel : {"bin/jspp_test.exe", "../bin/jspp_test.exe", "./jspp_test.exe"}) {
        if (std::filesystem::exists(rel)) {
            return std::filesystem::absolute(rel).string();
        }
    }
    return {};
}

bool interopChildMode() {
#ifdef _WIN32
    char*  buf = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, "JSPP_TRAMPOLINE_CHILD") == 0 && buf != nullptr) {
        bool enabled = (len > 1); // "1" including the terminator
        free(buf);
        return enabled;
    }
    return false;
#else
    return std::getenv("JSPP_TRAMPOLINE_CHILD") != nullptr;
#endif
}

} // namespace


// ===========================================================================
// 1. Ownership transfer and asynchronous dispatch
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: transfer and async dispatch") {
    using namespace jspp;
    FooTrampoline::resetCounters();

    FooManager manager;
    int        uidA = 0;
    int        uidB = 0;

    {
        EngineScope scope{engine.get()};
        registerAll(*engine);
        mountManager(*engine, manager);

        engine->evalScript(String::newString(kScriptSetup));
        engine->evalScript(String::newString(R"(
            globalThis.uidA = (function () {
                const f = new MyFoo('a');
                globalThis.fooA = f;
                return globalThis.manager.start(f);
            })();
            globalThis.uidB = (function () {
                const f = new MyFoo('b');
                globalThis.fooB = f;
                return globalThis.manager.start(f);
            })();
        )"));

        uidA = engine->globalThis().get(String::newString("uidA")).asNumber().getInt32();
        uidB = engine->globalThis().get(String::newString("uidB")).asNumber().getInt32();

        // The manager owns both instances; the uid map keys them apart.
        REQUIRE(uidA != uidB);
        CHECK(manager.has(uidA));
        CHECK(manager.has(uidB));
        CHECK(FooTrampoline::s_destroyed == 0);
    }

    // The worker thread models the asynchronous scheduler: it enters the
    // engine through the trampoline scope from a thread without an active
    // scope. The main-thread scope above must be released first (QuickJS
    // serializes engine access through the scope mutex).
    std::string describeResult;
    std::string workerError;
    std::thread worker([&manager, uidA, uidB, &describeResult, &workerError]() {
        try {
            manager.dispatch(uidA, 7);
            manager.dispatch(uidB, 8);
            describeResult = manager.describeUid(uidB);
        } catch (std::exception const& e) {
            workerError = e.what();
        }
    });
    worker.join();
    REQUIRE(workerError.empty());
    REQUIRE(describeResult == "b-desc");

    {
        EngineScope scope{engine.get()};
        REQUIRE(evalStr(*engine, "globalThis.tickLog.join(',')") == "a:7,b:8");
    }

    // Releasing both uids runs the virtual destructor chain exactly once per
    // instance (delete through AbstractFoo* requires the virtual destructor).
    CHECK(manager.stop(uidA));
    CHECK(manager.stop(uidB));
    CHECK(FooTrampoline::s_destroyed == 2);
}


// ===========================================================================
// 2. stop(uid) release semantics
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: stop releases by uid") {
    using namespace jspp;
    FooTrampoline::resetCounters();

    FooManager manager;

    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountManager(*engine, manager);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.uid = (function () {
            const f = new MyFoo('a');
            globalThis.foo = f;
            return globalThis.manager.start(f);
        })();
        globalThis.hasBefore = globalThis.manager.has(globalThis.uid);
        globalThis.stopResult = globalThis.manager.stop(globalThis.uid);
        globalThis.hasAfter = globalThis.manager.has(globalThis.uid);
        globalThis.stopAgain = globalThis.manager.stop(globalThis.uid);
        globalThis.stopUnknown = globalThis.manager.stop(4242);
        globalThis.dispatchGone = globalThis.manager.dispatch(globalThis.uid, 1);
    )"));

    REQUIRE(evalStr(*engine, "String(globalThis.hasBefore)") == "true");
    REQUIRE(evalStr(*engine, "String(globalThis.stopResult)") == "true");
    REQUIRE(evalStr(*engine, "String(globalThis.hasAfter)") == "false");
    REQUIRE(evalStr(*engine, "String(globalThis.stopAgain)") == "false");
    REQUIRE(evalStr(*engine, "String(globalThis.stopUnknown)") == "false");
    REQUIRE(evalStr(*engine, "String(globalThis.dispatchGone)") == "false");
    REQUIRE(FooTrampoline::s_destroyed == 1);

    // Repeated garbage collection must not free the transferred instance
    // again: the script wrapper's holder is expired and owns nothing.
    runFullGc(*engine);
    REQUIRE(FooTrampoline::s_destroyed == 1);
}


// ===========================================================================
// 3. Post-transfer access rules
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: post-transfer access rules") {
    using namespace jspp;
    FooTrampoline::resetCounters();

    FooManager manager;

    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountManager(*engine, manager);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.uid = (function () {
            const f = new MyFoo('a');
            globalThis.foo = f;
            return globalThis.manager.start(f);
        })();
        try { AbstractFoo.prototype.onTick.call(globalThis.foo, 1); globalThis.r1 = 'no-throw'; }
        catch (e) {
            globalThis.r1 = String(e.message).indexOf('Accessing destroyed instance') !== -1 ? 'expired' : 'other';
        }
        try { globalThis.manager.start(globalThis.foo); globalThis.r2 = 'no-throw'; }
        catch (e) {
            globalThis.r2 = String(e.message).indexOf('Cannot transfer ownership') !== -1 ? 'rejected' : 'other';
        }
        globalThis.r3 = globalThis.foo.customInfo();
    )"));

    // The bound native method unwraps the payload first; the holder was
    // emptied by the ownership transfer, so unwrap must fail cleanly. The
    // script subclass shadows the native binding on the prototype chain, so
    // the probe calls the native method explicitly with the wrapper as
    // receiver.
    REQUIRE(evalStr(*engine, "globalThis.r1") == "expired");
    // A second transfer attempt must be rejected instead of releasing a
    // second time.
    REQUIRE(evalStr(*engine, "globalThis.r2") == "rejected");
    // Plain script methods bypass the native wrapper entirely and keep
    // working on the transferred object.
    REQUIRE(evalStr(*engine, "globalThis.r3") == "custom-a");
}


// ===========================================================================
// 4a. Ownership-transfer guards: holders that are not a unique_ptr
//
// All three sub-cases use NativeFoo on purpose. The guards live in the
// TypeConverter and are holder-type-dependent, not trampoline-dependent, and
// a trampoline-bearing wrapper would keep a tracked handle alive past the
// engine teardown of the fixture, which the lifecycle contract forbids.
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: non-unique_ptr holders are rejected") {
    using namespace jspp;

    FooManager manager;

    // Case-local C++ implementations. The reference wrappers must request
    // kReference explicitly: kAutomatic resolves a copyable lvalue to kCopy,
    // which would hand start() a fresh unique_ptr copy and defeat the guard.
    std::shared_ptr<NativeFoo> const sharedFoo = std::make_shared<NativeFoo>();
    NativeFoo                        rawFoo;
    NativeFoo const                  constFoo;

    EngineScope scope{engine.get()};
    engine->registerClass(kNativeFooMeta);
    engine->registerClass(kManagerMeta);
    mountManager(*engine, manager);

    engine->globalThis().set(
        String::newString("openSharedFoo"),
        Function::newFunction(jspp::binding::cpp_func([sf = sharedFoo]() -> std::shared_ptr<NativeFoo> { return sf; }))
    );
    engine->globalThis().set(
        String::newString("openRawFoo"),
        Function::newFunction(jspp::binding::cpp_func(
            [&rawFoo]() -> NativeFoo& { return rawFoo; }, //
            binding::ReturnValuePolicy::kReference
        ))
    );
    engine->globalThis().set(
        String::newString("openConstFoo"),
        Function::newFunction(jspp::binding::cpp_func(
            [&constFoo]() -> NativeFoo const& { return constFoo; }, //
            binding::ReturnValuePolicy::kReference
        ))
    );

    engine->evalScript(String::newString("globalThis.manager = openManager();"));
    engine->evalScript(String::newString("globalThis.sharedFoo = openSharedFoo();"));
    engine->evalScript(String::newString("globalThis.rawFoo = openRawFoo();"));
    engine->evalScript(String::newString("globalThis.constFoo = openConstFoo();"));
    engine->evalScript(String::newString(R"(
        try { globalThis.manager.start(globalThis.sharedFoo); globalThis.r1 = 'no-throw'; }
        catch (e) {
            globalThis.r1 = String(e.message).indexOf('not uniquely owned') !== -1 ? 'rejected' : 'other';
        }
    )"));
    engine->evalScript(String::newString(R"(
        try { globalThis.manager.start(globalThis.rawFoo); globalThis.r2 = 'no-throw'; }
        catch (e) {
            globalThis.r2 = String(e.message).indexOf('not uniquely owned') !== -1 ? 'rejected' : 'other';
        }
    )"));
    engine->evalScript(String::newString(R"(
        try { globalThis.manager.start(globalThis.constFoo); globalThis.r3 = 'no-throw'; }
        catch (e) {
            globalThis.r3 = String(e.message).indexOf('object is const') !== -1 ? 'rejected' : 'other';
        }
    )"));

    // shared_ptr holders cannot release unique ownership; non-owning
    // references have nothing to release; const instances cannot hand out a
    // mutable unique_ptr.
    REQUIRE(evalStr(*engine, "globalThis.r1") == "rejected");
    REQUIRE(evalStr(*engine, "globalThis.r2") == "rejected");
    REQUIRE(evalStr(*engine, "globalThis.r3") == "rejected");

    // The failed attempts consumed no uid slot and destroyed nothing: the
    // guards fire before any release happens.
    CHECK_FALSE(manager.has(1));
}


// ===========================================================================
// 4b. Ownership-transfer guards: registration missing implements<>
//
// The transfer-rejection assertions complete before the engine is destroyed.
// The scenario leaves a JS-created trampoline that is never transferred (the
// failed start keeps the payload as owner) and unreferenced from the script,
// so the tracked-handle loop at engine destruction releases the last strong
// reference. The loop defers the JS-value release to a surviving scope, so
// the finalizer cascade cannot re-enter the handle being processed, and the
// child process must exit cleanly.
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: missing implements rejects the transfer") {
    auto exe = selfExePath();
    REQUIRE_FALSE(exe.empty());
    REQUIRE(exe.find('\0') == std::string::npos);

#ifdef _WIN32
    _putenv("JSPP_TRAMPOLINE_CHILD=1");
    // _spawnl does not quote arguments itself: quote the filter so the child
    // receives it as a single argv entry.
    auto code = _spawnl(
        _P_WAIT,
        exe.c_str(),
        exe.c_str(),
        "\"TrampolineManager: child - missing implements rejects the transfer\"",
        nullptr
    );
    _putenv("JSPP_TRAMPOLINE_CHILD=");
#else
    setenv("JSPP_TRAMPOLINE_CHILD", "1", 1);
    // Single quotes: neither the path nor the filter contains characters that
    // need escaping inside them.
    auto command = "'" + exe + "' 'TrampolineManager: child - missing implements rejects the transfer'";
    auto code    = std::system(command.c_str());
    unsetenv("JSPP_TRAMPOLINE_CHILD");
#endif

    // The rejection is reported and the engine teardown with an
    // untransferred, unreferenced trampoline completes cleanly.
    REQUIRE(code == 0);
}

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: child - missing implements rejects the transfer") {
    using namespace jspp;

    if (!interopChildMode()) {
        SUCCEED("runs only in the dedicated child process");
        return;
    }

    FooManager manager;

    EngineScope scope{engine.get()};
    // BareFoo is registered without implements<AbstractFoo>(): the meta has
    // no cast path to the interface type.
    engine->registerClass(kBareFooMeta);
    engine->registerClass(kManagerMeta);
    mountManager(*engine, manager);

    engine->evalScript(String::newString(R"(
        globalThis.manager = openManager();
        try {
            const f = new BareFoo();
            globalThis.manager.start(f);
            globalThis.r1 = 'no-throw';
        } catch (e) {
            globalThis.r1 = String(e.message).indexOf('Type mismatch') !== -1 ? 'rejected' : 'other';
        }
    )"));

    // The polymorphic cast from the registered type to AbstractFoo fails
    // before any ownership release, so start() reports the configuration
    // error instead of producing a mis-cast pointer.
    REQUIRE(evalStr(*engine, "globalThis.r1") == "rejected");
    CHECK_FALSE(manager.has(1));

    // The instance stays owned by its payload and unreferenced from the
    // script; the engine destruction at fixture teardown runs the
    // tracked-handle loop against it and must complete cleanly.
}


// ===========================================================================
// 5. Self-destruction from inside an override
//
// The trampoline macro completes cleanly when the script override destroys
// the instance mid-call: the override return path returns from the trampoline
// method directly, and the base-class fallback only runs when the override is
// absent or reached through a super() call. Both fallback paths are
// unreachable after the ownership transfer (the script-side super() unwrap
// throws on the expired holder), so a synchronous release inside the override
// is safe at the macro level. The deferred API additionally keeps the pointer
// valid for the C++ caller after the virtual call returns.
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: deferred release inside the override keeps the frame valid") {
    using namespace jspp;
    FooTrampoline::resetCounters();
    AbstractFoo::s_base_on_stop = 0;

    FooManager manager;
    int        uid = 0;

    {
        EngineScope scope{engine.get()};
        registerAll(*engine);
        mountManager(*engine, manager);

        engine->evalScript(String::newString(R"(
            globalThis.manager = openManager();
            globalThis.stopLog = [];
            class MyFoo extends AbstractFoo {
                constructor(tag) {
                    super();
                    this.tag = tag;
                }
                onStop() {
                    globalThis.stopLog.push('onStop');
                    globalThis.manager.stopDeferred(globalThis.uid);
                }
            }
            globalThis.uid = (function () {
                const f = new MyFoo('a');
                globalThis.foo = f;
                return globalThis.manager.start(f);
            })();
        )"));
        uid = engine->globalThis().get(String::newString("uid")).asNumber().getInt32();
        REQUIRE(uid > 0);
    }

    // requestStop triggers the trampoline; the script override releases its
    // own slot through the deferred API, which moves the instance out of the
    // table without destroying it, so the C++ caller can keep using the
    // pointer after the virtual call returns.
    REQUIRE(manager.requestStop(uid));
    CHECK_FALSE(manager.has(uid));
    CHECK(manager.hasDeferred());

    {
        EngineScope scope{engine.get()};
        REQUIRE(evalStr(*engine, "globalThis.stopLog.join(',')") == "onStop");
    }

    // The macro returns through the override path; the base-class fallback
    // does not run for a called override.
    CHECK(AbstractFoo::s_base_on_stop == 0);
    CHECK(FooTrampoline::s_destroyed == 0);

    // The actual destruction happens after the call stack has unwound.
    manager.drainDeferred();
    CHECK(FooTrampoline::s_destroyed == 1);
}

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: synchronous release inside the override unwinds cleanly") {
    using namespace jspp;
    FooTrampoline::resetCounters();
    AbstractFoo::s_base_on_stop = 0;

    FooManager manager;
    int        uid = 0;

    {
        EngineScope scope{engine.get()};
        registerAll(*engine);
        mountManager(*engine, manager);

        engine->evalScript(String::newString(R"(
            globalThis.manager = openManager();
            globalThis.stopLog = [];
            class MyFoo extends AbstractFoo {
                constructor(tag) {
                    super();
                    this.tag = tag;
                }
                onStop() {
                    globalThis.stopLog.push('onStop');
                    globalThis.manager.stop(globalThis.uid);
                }
            }
            globalThis.uid = (function () {
                const f = new MyFoo('a');
                globalThis.foo = f;
                return globalThis.manager.start(f);
            })();
        )"));
        uid = engine->globalThis().get(String::newString("uid")).asNumber().getInt32();
        REQUIRE(uid > 0);
    }

    // The script override erases the instance synchronously; the trampoline
    // is destroyed while its own macro frame is still running. The macro
    // returns through the override path without touching the freed object,
    // so the call unwinds cleanly on both backends. The C++ caller must not
    // touch the released pointer afterwards (plain ownership discipline).
    REQUIRE(manager.requestStop(uid));
    CHECK_FALSE(manager.has(uid));
    CHECK(FooTrampoline::s_destroyed == 1);
    CHECK(AbstractFoo::s_base_on_stop == 0);

    {
        EngineScope scope{engine.get()};
        REQUIRE(evalStr(*engine, "globalThis.stopLog.join(',')") == "onStop");
    }
}

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: base-class fallback runs when the override is absent") {
    using namespace jspp;
    FooTrampoline::resetCounters();
    AbstractFoo::s_base_on_stop = 0;

    FooManager manager;
    int        uid = 0;

    {
        EngineScope scope{engine.get()};
        registerAll(*engine);
        mountManager(*engine, manager);

        engine->evalScript(String::newString(R"(
            globalThis.manager = openManager();
            class MyFoo extends AbstractFoo {
                constructor(tag) {
                    super();
                    this.tag = tag;
                }
                // no onStop override: the native tag on the prototype makes
                // the trampoline fall through to the base implementation
            }
            globalThis.uid = (function () {
                const f = new MyFoo('a');
                globalThis.foo = f;
                return globalThis.manager.start(f);
            })();
        )"));
        uid = engine->globalThis().get(String::newString("uid")).asNumber().getInt32();
        REQUIRE(uid > 0);
    }

    // Without a script override the macro skips the override lookup (native
    // tag) and runs the base-class fallback, which writes a member of the
    // instance.
    REQUIRE(manager.requestStop(uid));
    CHECK(AbstractFoo::s_base_on_stop == 1);
    CHECK(FooTrampoline::s_destroyed == 0);
    CHECK(manager.has(uid));
}

// ===========================================================================
// 6a. Garbage collection with a script-held reference
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: script-held reference survives gc") {
    using namespace jspp;
    FooTrampoline::resetCounters();

    FooManager manager;

    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountManager(*engine, manager);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.uid = (function () {
            const f = new MyFoo('a');
            globalThis.foo = f;
            return globalThis.manager.start(f);
        })();
    )"));

    runFullGc(*engine);

    // The script holds the reference, so the override survives collection on
    // both backends and dispatch reaches the script implementation.
    REQUIRE(evalStr(*engine, "String(globalThis.manager.dispatch(globalThis.uid, 3))") == "true");
    REQUIRE(evalStr(*engine, "globalThis.tickLog.join(',')") == "a:3");
    REQUIRE(FooTrampoline::s_destroyed == 0);

    // Release through stop; further gc must not double free.
    REQUIRE(evalStr(*engine, "String(globalThis.manager.stop(globalThis.uid))") == "true");
    REQUIRE(FooTrampoline::s_destroyed == 1);
    runFullGc(*engine);
    REQUIRE(FooTrampoline::s_destroyed == 1);
}


// ===========================================================================
// 6a2. Ownership that stays with the script
//
// Not every usage transfers ownership: an instance can live entirely on the
// script side, in which case the script reference is the only owner and the
// script object's gc lifetime is the native instance's lifetime. Any fix to
// the engine-invalidation defects must not change this ownership mode, so it
// is pinned here without any manager involvement.
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: script-owned instance follows the script reference") {
    using namespace jspp;
    FooTrampoline::resetCounters();

    EngineScope scope{engine.get()};
    registerAll(*engine);

    engine->evalScript(String::newString(R"(
        globalThis.tickLog = [];
        class MyFoo extends AbstractFoo {
            constructor(tag) {
                super();
                this.tag = tag;
            }
            onTick(tick) { globalThis.tickLog.push(this.tag + ':' + tick); }
        }
        globalThis.foo = (function () { return new MyFoo('a'); })();
        // Ends on a non-instance value so the evalScript completion handle
        // does not keep the instance alive (V8 handle slots are roots).
        true;
    )"));

    runFullGc(*engine);

    // The script holds the reference: the instance survives collection on
    // both backends and the override stays reachable.
    REQUIRE(evalStr(*engine, "String(globalThis.foo.onTick(1))") == "undefined");
    REQUIRE(evalStr(*engine, "globalThis.tickLog.join(',')") == "a:1");
    REQUIRE(FooTrampoline::s_destroyed == 0);

    // Dropping the reference collects the instance exactly once: on QuickJS
    // through the gc_mark cycle break, on V8 through the weak handle. The
    // script entry checkpoint overwrites the stale stack slots left by the
    // creation call so the conservative stack scan cannot pin the object.
    engine->evalScript(String::newString("globalThis.foo = null;"));
    engine->evalScript(String::newString("0"));
    runFullGc(*engine);
    engine->evalScript(String::newString("0"));
    REQUIRE(FooTrampoline::s_destroyed == 1);
    runFullGc(*engine);
    REQUIRE(FooTrampoline::s_destroyed == 1);
}


// ===========================================================================
// 6b. Garbage collection without a script reference (backend divergence)
// ===========================================================================

#ifdef JSPP_BACKEND_QUICKJS
TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: manager-held instance survives dropped reference") {
    using namespace jspp;
    FooTrampoline::resetCounters();

    FooManager manager;

    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountManager(*engine, manager);

    // The IIFE drops the script reference entirely; only the manager-side
    // unique_ptr keeps the instance alive.
    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.uid = (function () {
            const f = new MyFoo('a');
            return globalThis.manager.start(f);
        })();
    )"));

    runFullGc(*engine);

    // QuickJS: the trampoline holds a strong reference back to the script
    // object, so the override stays reachable and dispatch must reach it.
    REQUIRE(evalStr(*engine, "String(globalThis.manager.dispatch(globalThis.uid, 5))") == "true");
    REQUIRE(evalStr(*engine, "globalThis.tickLog.join(',')") == "a:5");
    REQUIRE(FooTrampoline::s_destroyed == 0);

    REQUIRE(evalStr(*engine, "String(globalThis.manager.stop(globalThis.uid))") == "true");
    REQUIRE(FooTrampoline::s_destroyed == 1);
}
#endif

#ifdef JSPP_BACKEND_V8
TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: manager-held instance survives dropped reference (V8)") {
    using namespace jspp;
    FooTrampoline::resetCounters();

    FooManager manager;

    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountManager(*engine, manager);

    // The IIFE drops the script reference entirely; the ownership transfer
    // pins the script handle to a strong reference, so the override stays
    // reachable on V8 exactly as on QuickJS.
    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.uid = (function () {
            const f = new MyFoo('a');
            globalThis.weakFoo = new WeakRef(f);
            return globalThis.manager.start(f);
        })();
    )"));

    auto const uid = engine->globalThis().get(String::newString("uid")).asNumber().getInt32();

    // Script entry checkpoint BEFORE collection: the IIFE leaves stale stack
    // slots pointing at the instance, and a fresh script entry overwrites
    // them so the conservative stack scan no longer pins the object.
    engine->evalScript(String::newString("0"));
    runFullGc(*engine);
    // Second checkpoint so pending weak callbacks complete before dispatch.
    engine->evalScript(String::newString("0"));

    // The pinned strong reference keeps the script object alive: the WeakRef
    // still derefs and the dispatch reaches the script implementation.
    REQUIRE(evalStr(*engine, "String(globalThis.weakFoo.deref() === undefined)") == "false");
    REQUIRE(evalStr(*engine, "String(globalThis.manager.dispatch(globalThis.uid, 5))") == "true");
    REQUIRE(evalStr(*engine, "globalThis.tickLog.join(',')") == "a:5");
    REQUIRE(FooTrampoline::s_destroyed == 0);

    // stop() releases the instance and drops the pin; a later collection
    // reclaims the script object without a double free.
    REQUIRE(evalStr(*engine, "String(globalThis.manager.stop(globalThis.uid))") == "true");
    REQUIRE(FooTrampoline::s_destroyed == 1);
    engine->evalScript(String::newString("0"));
    runFullGc(*engine);
    REQUIRE(FooTrampoline::s_destroyed == 1);
}
#endif


// ===========================================================================
// 7. Engine-destruction ordering
//
// A C++-owned manager outliving the engine leaves two paths that must stay
// safe once the engine is gone:
// a) destroying a tracked handle after engine destruction: the handle's
//    engine pointer is cleared by the destruction loop, so the late untrack
//    skips against a null pointer;
// b) dispatching after engine destruction: the trampoline reads its engine
//    through the handle and skips the script lookup, falling through to the
//    base-class fallback or the pure-virtual exception.
// Both scenarios run in a child process: the parent case spawns the child and
// asserts a clean exit, the child case carries the scenario and is gated on
// the child-mode environment variable.
// ===========================================================================

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: post-engine-destruction instance destruction") {
    auto exe = selfExePath();
    REQUIRE_FALSE(exe.empty());
    // An embedded NUL would silently truncate the shell command built below.
    REQUIRE(exe.find('\0') == std::string::npos);

#ifdef _WIN32
    _putenv("JSPP_TRAMPOLINE_CHILD=1");
    // _spawnl does not quote arguments itself: quote the filter so the child
    // receives it as a single argv entry.
    auto code = _spawnl(
        _P_WAIT,
        exe.c_str(),
        exe.c_str(),
        "\"TrampolineManager: child - post-engine-destruction instance destruction\"",
        nullptr
    );
    _putenv("JSPP_TRAMPOLINE_CHILD=");
#else
    setenv("JSPP_TRAMPOLINE_CHILD", "1", 1);
    // Single quotes: neither the path nor the filter contains characters that
    // need escaping inside them.
    auto command = "'" + exe + "' 'TrampolineManager: child - post-engine-destruction instance destruction'";
    auto code    = std::system(command.c_str());
    unsetenv("JSPP_TRAMPOLINE_CHILD");
#endif

    // The child survives the engine-invalidation paths (invalidated engine
    // pointers, safe post-destruction untrack) and exits cleanly.
    REQUIRE(code == 0);
}

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: child - post-engine-destruction instance destruction") {
    using namespace jspp;

    if (!interopChildMode()) {
        SUCCEED("runs only in the dedicated child process");
        return;
    }

    FooManager manager;
    int        uid = 0;
    {
        EngineScope scope{engine.get()};
        registerAll(*engine);
        mountManager(*engine, manager);

        engine->evalScript(String::newString(kScriptSetup));
        engine->evalScript(String::newString(R"(
            globalThis.uid = (function () {
                const f = new MyFoo('a');
                globalThis.foo = f;
                return globalThis.manager.start(f);
            })();
        )"));
        uid = engine->globalThis().get(String::newString("uid")).asNumber().getInt32();
        REQUIRE(uid > 0);
        REQUIRE(manager.has(uid));
    }

    TestTrackedHandle handle;
    {
        EngineScope scope{engine.get()};
        handle.attach(engine.get());
    }

    // Destroy the engine while the manager still owns the instance.
    engine.reset();

    // The tracked-handle association ran its destruction callback.
    CHECK(handle.notified);
    // The trampoline reads its engine through the handle; the destruction
    // loop cleared that pointer, so the hook reports the engine as gone.
    auto* tramp = dynamic_cast<FooTrampoline*>(manager.peek(uid));
    REQUIRE(tramp != nullptr);
    CHECK_FALSE(tramp->enginePointerRetained());

    // Destroying the tracked handle after engine destruction untracks
    // against a null pointer and must be a no-op.
    CHECK(manager.stop(uid));
    CHECK(FooTrampoline::s_destroyed == 1);
}


TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: virtual call after engine destruction") {
    auto exe = selfExePath();
    REQUIRE_FALSE(exe.empty());
    REQUIRE(exe.find('\0') == std::string::npos);

#ifdef _WIN32
    _putenv("JSPP_TRAMPOLINE_CHILD=1");
    auto code = _spawnl(
        _P_WAIT,
        exe.c_str(),
        exe.c_str(),
        "\"TrampolineManager: child - virtual call after engine destruction\"",
        nullptr
    );
    _putenv("JSPP_TRAMPOLINE_CHILD=");
#else
    setenv("JSPP_TRAMPOLINE_CHILD", "1", 1);
    auto command = "'" + exe + "' 'TrampolineManager: child - virtual call after engine destruction'";
    auto code    = std::system(command.c_str());
    unsetenv("JSPP_TRAMPOLINE_CHILD");
#endif

    // The dispatch is rejected without touching the dead engine (silent
    // no-op for the void pure virtual, exception for the non-void one).
    REQUIRE(code == 0);
}

TEST_CASE_METHOD(TrampolineManagerFixture, "TrampolineManager: child - virtual call after engine destruction") {
    using namespace jspp;

    if (!interopChildMode()) {
        SUCCEED("runs only in the dedicated child process");
        return;
    }

    FooManager manager;
    int        uid = 0;
    {
        EngineScope scope{engine.get()};
        registerAll(*engine);
        mountManager(*engine, manager);

        engine->evalScript(String::newString(kScriptSetup));
        engine->evalScript(String::newString(R"(
            globalThis.uid = (function () {
                const f = new MyFoo('a');
                globalThis.foo = f;
                return globalThis.manager.start(f);
            })();
        )"));
        uid = engine->globalThis().get(String::newString("uid")).asNumber().getInt32();
        REQUIRE(uid > 0);
        REQUIRE(manager.has(uid));
    }

    engine.reset();

    // The trampoline reads its engine through the handle and skips the script
    // lookup: the void pure virtual is a silent no-op and the non-void one
    // throws.
    CHECK(manager.dispatch(uid, 1));
    CHECK(FooTrampoline::s_destroyed == 0);
    REQUIRE_THROWS_AS(manager.describeUid(uid), Exception);
}
