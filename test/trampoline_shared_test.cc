// Shared ownership of a script subclass.
//
// A trampoline instance can be shared with C++ through std::shared_ptr. The binding layer creates
// the block that carries the script keep-alive when an instance reference is handed to C++ code,
// so a script override stays reachable while C++ holds a reference and is released by the
// refcount once it does not. The owning control block built at construction is deliberately
// invisible to enable_shared_from_this, so the block built at the first pass to C++ registers
// instead; references the class derives from itself then also keep the wrapper alive.
//
// The shared carrier comes from one of two places. SharedTramp derives enable_shared_from_this, so
// the binding infers the shared carrier. PlainSharedTramp does not derive it and declares the
// holder with defClass<T, std::shared_ptr<T>>(...). A declared holder also lets a constructor
// factory return std::make_shared, which a trampoline without a declared holder cannot.
//
// Case groups, against the trampoline lifecycle truth table under docs/goal/:
// 1. Script-owned instance: the override is reachable and the pair is released once the script
//    reference is gone, with no keep-alive involved.
// 2. Passing to C++: the override survives the script dropping its reference and both sides are
//    freed once C++ releases too. This is the row that used to read a collected wrapper. The pass is
//    checked for a reference of the trampoline type and of its interface type, which share one
//    keep-alive; returning the interface type to script must give back the bound wrapper.
// 3. Release by C++: the wrapper keeps owning the instance, so script calls stay valid.
// 4. One keep-alive per payload: repeated conversions share a single control block.
// 5. shared_from_this availability: it throws before the first pass to C++ and again after the
//    keep-alive block is gone, and a new pass rebuilds it. Recorded so an unintended change shows.
// 6. Engine teardown with a live C++ reference: a call through that reference falls back instead
//    of touching the freed runtime, and the keep-alive is released by the engine's own destruction
//    flow, so a late release cannot corrupt it. Runs in a child process.
// 7. Conversion guards: a null argument converts to an empty reference, and a trampoline owned by
//    a unique holder reports that no shared owner exists instead of handing out a borrowed alias.
// 8. Declared shared holder without enable_shared_from_this: construction, the trampoline and
//    interface parameter types, a constructor factory returning std::make_shared, the shared_ptr
//    return reusing the bound wrapper, and the rejected unique transfer.
//
// Compile-time fences are asserted by static_assert in binding/TypeConverter.h and cannot be pinned
// by a runtime case. The rejected shapes are kept here as documentation:
//   - a bound method or property returning std::shared_ptr<SharedTramp> (it derives
//     enable_shared_from_this);
//   - a function passed to .ctor() that returns std::shared_ptr<SharedTramp>;
//   - a shared factory for a trampoline that declares no holder.

#include "catch2/catch_test_macros.hpp"

#include "child_process_test_util.h"
#include "jspp/Jspp.h"
#include "jspp/binding/BindingUtils.h"
#include "jspp/binding/MetaBuilder.h"
#include "jspp/binding/ReturnValuePolicy.h"
#include "jspp/core/Engine.h"
#include "jspp/core/EngineScope.h"
#include "jspp/core/Trampoline.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace jspp;

// Business-side interface implemented by a script subclass.
class SShared {
public:
    virtual ~SShared()        = default;
    virtual int value() const = 0;
};

// Host-side cache of references the instance derived itself, which is what a shared_from_this
// caller stores. Kept outside the instance so it cannot keep the instance alive on its own.
std::vector<std::shared_ptr<SShared>> g_selfRefs;

// Trampoline with enable_shared_from_this: the shape the keep-alive block is built for.
class SharedTramp : public SShared, public jspp::enable_trampoline, public std::enable_shared_from_this<SharedTramp> {
public:
    SharedTramp() { ++s_alive; }

    ~SharedTramp() override {
        --s_alive;
        ++s_destroyed;
    }

    int value() const override { JSPP_OVERRIDE_PURE(int, SShared, "value", value); }

    // Reports whether shared_from_this resolves. The derived reference dies with the call, so the
    // probe cannot extend the lifetime it is observing.
    bool selfClaimed() {
        try {
            (void)this->shared_from_this();
            return true;
        } catch (std::bad_weak_ptr const&) {
            return false;
        }
    }

    // Stores a self-derived reference the way business code would.
    void cacheSelf() { g_selfRefs.emplace_back(this->shared_from_this()); }


    inline static int s_alive     = 0;
    inline static int s_destroyed = 0;

    static void resetCounters() {
        s_alive     = 0;
        s_destroyed = 0;
        g_selfRefs.clear();
    }
};

// Trampoline without enable_shared_from_this. Script-created instances are owned by a unique
// holder, so there is no shared owner to hand out.
class UniqueTramp : public SShared, public jspp::enable_trampoline {
public:
    int value() const override { JSPP_OVERRIDE_PURE(int, SShared, "value", value); }
};

// Trampoline without enable_shared_from_this, carried by the holder declared on its binding.
class PlainSharedTramp : public SShared, public jspp::enable_trampoline {
public:
    PlainSharedTramp() { ++s_alive; }

    explicit PlainSharedTramp(int seed) : seed_(seed) { ++s_alive; }

    ~PlainSharedTramp() override {
        --s_alive;
        ++s_destroyed;
    }

    int value() const override { JSPP_OVERRIDE_PURE(int, SShared, "value", value); }

    int seed() const { return seed_; }

    inline static int s_alive     = 0;
    inline static int s_destroyed = 0;

    static void resetCounters() {
        s_alive     = 0;
        s_destroyed = 0;
    }

private:
    int seed_ = 0;
};

// Mirrors the audited shape: the host keeps references in a container and reads the abstract
// interface through them.
class SharedHost {
public:
    void adopt(std::shared_ptr<SharedTramp> inst) { held_.push_back(std::move(inst)); }

    // The interface-typed pass: the caller stores the abstract type of the same instance.
    void adoptInterface(std::shared_ptr<SShared> inst) { ifaces_.push_back(std::move(inst)); }

    // Returns the held instance through the interface type. The wrapper bound to the instance must
    // come back unchanged.
    std::shared_ptr<SShared> interfaceRef() { return held_.empty() ? nullptr : held_.front(); }

    int ifaceCount() const { return static_cast<int>(ifaces_.size()); }

    int ifaceFirstValue() const { return ifaces_.empty() || !ifaces_.front() ? -1 : ifaces_.front()->value(); }

    void releaseIfaces() { ifaces_.clear(); }

    int heldCount() const { return static_cast<int>(held_.size()); }

    int firstValue() const { return held_.empty() || !held_.front() ? -1 : held_.front()->value(); }

    // References to the block created by the binding layer. Repeated passes that share one block
    // raise this count; a fresh block per pass would leave each entry at one.
    int firstOwners() const { return held_.empty() ? 0 : static_cast<int>(held_.front().use_count()); }

    void releaseAll() { held_.clear(); }

    void adoptPlain(std::shared_ptr<PlainSharedTramp> inst) { plain_ = std::move(inst); }

    int plainValue() const { return plain_ ? plain_->value() : -1; }

    std::shared_ptr<PlainSharedTramp> plainRef() const { return plain_; }

    void releasePlain() { plain_.reset(); }

private:
    std::vector<std::shared_ptr<SharedTramp>> held_;
    std::vector<std::shared_ptr<SShared>>     ifaces_;
    std::shared_ptr<PlainSharedTramp>         plain_;
};

// Metas (file-level static: metas are stored by address)

static auto const kSharedTrampMeta = jspp::binding::defClass<SharedTramp>("SharedTramp")
                                         .ctor<>()
                                         .implements<SShared>()
                                         .method("value", &SharedTramp::value)
                                         .method("selfClaimed", &SharedTramp::selfClaimed)
                                         .method("cacheSelf", &SharedTramp::cacheSelf)
                                         .build();

static auto const kUniqueTrampMeta = jspp::binding::defClass<UniqueTramp>("UniqueTramp")
                                         .ctor<>()
                                         .implements<SShared>()
                                         .method("value", &UniqueTramp::value)
                                         .build();

static auto const kPlainSharedTrampMeta =
    jspp::binding::defClass<PlainSharedTramp, std::shared_ptr<PlainSharedTramp>>("PlainSharedTramp")
        .ctor<>()
        .ctor([](int seed) { return std::make_shared<PlainSharedTramp>(seed); })
        .implements<SShared>()
        .method("value", &PlainSharedTramp::value)
        .method("seed", &PlainSharedTramp::seed)
        .build();

static auto const kSharedHostMeta = jspp::binding::defClass<SharedHost>("SharedHost")
                                        .ctor(nullptr)
                                        .method("adopt", &SharedHost::adopt)
                                        .method("adoptInterface", &SharedHost::adoptInterface)
                                        .method("interfaceRef", &SharedHost::interfaceRef)
                                        .method("ifaceCount", &SharedHost::ifaceCount)
                                        .method("ifaceFirstValue", &SharedHost::ifaceFirstValue)
                                        .method("releaseIfaces", &SharedHost::releaseIfaces)
                                        .method("heldCount", &SharedHost::heldCount)
                                        .method("firstValue", &SharedHost::firstValue)
                                        .method("firstOwners", &SharedHost::firstOwners)
                                        .method("releaseAll", &SharedHost::releaseAll)
                                        .method("adoptPlain", &SharedHost::adoptPlain)
                                        .method("plainValue", &SharedHost::plainValue)
                                        .method("plainRef", &SharedHost::plainRef)
                                        .method("releasePlain", &SharedHost::releasePlain)
                                        .build();

struct SharedTrampFixture {
    std::unique_ptr<jspp::Engine> engine;

    SharedTrampFixture() { engine = std::make_unique<jspp::Engine>(); }
};

void registerAll(jspp::Engine& engine) {
    engine.registerClass(kSharedTrampMeta);
    engine.registerClass(kSharedHostMeta);
    engine.registerClass(kUniqueTrampMeta);
    engine.registerClass(kPlainSharedTrampMeta);
}

// Mounts a non-owning wrapper of a C++-owned host, plus a free function that converts its argument
// to a shared_ptr, so both pass paths are reachable from script.
void mountHost(jspp::Engine& engine, SharedHost& host) {
    engine.globalThis()->set(
        jspp::String::newString("openHost"), //
        jspp::Function::newFunction(
            jspp::binding::cpp_func(
                [&host]() -> SharedHost& { return host; }, //
                jspp::binding::ReturnValuePolicy::kReference
            )
        )
    );
    engine.globalThis()->set(
        jspp::String::newString("sharedOf"), //
        jspp::Function::newFunction(jspp::binding::cpp_func([](std::shared_ptr<UniqueTramp> inst) -> int {
            return inst ? 1 : 0;
        }))
    );
    engine.globalThis()->set(
        jspp::String::newString("takePlain"), //
        jspp::Function::newFunction(jspp::binding::cpp_func([](std::unique_ptr<PlainSharedTramp> inst) -> bool {
            return inst != nullptr;
        }))
    );
}

void runFullGc(jspp::Engine& engine, int attempts = 40) {
    // A keep-alive release needs several collection passes before it reaches the C++ object: the
    // script wrapper is freed first, then the payload that owns the instance. V8 also delivers its
    // payload deletion through a two-pass weak callback, so a single round is not enough.
    for (int i = 0; i < attempts; ++i) {
        engine.gc();
        // A script entry point is what lets a backend deliver queued weak-reference work, which a
        // bare gc call does not do on V8.
        engine.evalScript(jspp::String::newString("0"));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

std::string evalStr(jspp::Engine& engine, std::string const& expr) {
    return engine.evalScript(jspp::String::newString(expr))->asString()->getValue();
}

// Runs a C++ call that dispatches into a script override inside its own handle frame. The dispatch
// creates engine handles for the wrapper, and on V8 those stay rooted until the frame closes, which
// would otherwise keep the pair alive for the rest of the case.
template <typename Fn>
auto dispatched(jspp::Engine& engine, Fn&& fn) {
    jspp::StackFrameScope frame{engine};
    return std::forward<Fn>(fn)();
}

// Script subclass: the override derives its result from an own property, so reaching it proves the
// wrapper identity and the dynamic property both survived.
constexpr char const* kScriptSetup = R"(
    globalThis.host = openHost();
    class MyShared extends SharedTramp {
        constructor(seed) {
            super();
            this.seed = seed;
        }
        value() { return this.seed * 2; }
    }
    class MyPlainDefault extends PlainSharedTramp {
        constructor(seed) {
            super();
            this.seed = seed;
        }
        value() { return this.seed * 2; }
    }
    class MyPlainFactory extends PlainSharedTramp {
        constructor(seed) {
            super(seed);
        }
        value() { return this.seed() * 3; }
    }
)";

} // namespace

// ===========================================================================
// 1. Script-owned instance
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: script owns the instance alone") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(7);
        globalThis.v1 = globalThis.f.value();
    )"));

    // Without any C++ reference the wrapper owns the instance outright.
    REQUIRE(evalStr(*engine, "String(globalThis.v1)") == "14");
    REQUIRE(SharedTramp::s_alive == 1);
    // Nothing crossed to C++, so no keep-alive block exists.
    REQUIRE(evalStr(*engine, "String(globalThis.f.selfClaimed())") == "false");

    engine->evalScript(String::newString("globalThis.f = null;"));
    runFullGc(*engine);

    // No cycle holds either side, so both are released exactly once.
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 2. Override survives the script dropping its reference
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: passing to C++ keeps the override after script drop") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(7);
        globalThis.host.adopt(globalThis.f);
        globalThis.f = null;
    )"));

    REQUIRE(host.heldCount() == 1);

    // The script dropped its only reference and a full collection has run. C++ still holds the
    // instance, so calling the virtual must reach the override written in script instead of reading
    // a wrapper that is already gone.
    runFullGc(*engine);
    REQUIRE(dispatched(*engine, [&]() { return host.firstValue(); }) == 14);
    CHECK(SharedTramp::s_alive == 1);

    // Releasing the C++ side removes the keep-alive, so the next collection frees both sides.
    host.releaseAll();
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 2b. Interface-typed reference
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: interface reference keeps the same binding") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    // The parameter type is the interface std::shared_ptr<SShared>, not the trampoline class.
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(7);
        globalThis.host.adoptInterface(globalThis.f);
        globalThis.f = null;
    )"));
    REQUIRE(host.ifaceCount() == 1);

    runFullGc(*engine);
    REQUIRE(dispatched(*engine, [&]() { return host.ifaceFirstValue(); }) == 14);

    // Releasing the interface reference removes the keep-alive, so the next collection frees both sides.
    host.releaseIfaces();
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 2c. Return through the interface type
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: interface return reuses the bound wrapper") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(7);
        globalThis.f.marker = 'dyn';
        globalThis.host.adopt(globalThis.f);
        globalThis.g = globalThis.host.interfaceRef();
        globalThis.same = globalThis.g === globalThis.f;
        globalThis.sub = globalThis.g instanceof MyShared;
        globalThis.value = globalThis.g.value();
        globalThis.mark = globalThis.g.marker;
        globalThis.f = null;
        globalThis.g = null;
    )"));

    // The interface-typed return must not create a second wrapper.
    REQUIRE(evalStr(*engine, "String(globalThis.same)") == "true");
    REQUIRE(evalStr(*engine, "String(globalThis.sub)") == "true");
    // The override reads this.seed, so the result proves the receiver is the bound wrapper.
    REQUIRE(evalStr(*engine, "String(globalThis.value)") == "14");
    REQUIRE(evalStr(*engine, "globalThis.mark") == "dyn");

    // C++ keeps the only reference and still reaches the override.
    CHECK(dispatched(*engine, [&]() { return host.firstValue(); }) == 14);
    CHECK(SharedTramp::s_alive == 1);

    host.releaseAll();
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 3. Release by C++ keeps script calls valid
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: host release keeps script calls valid") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(9);
        globalThis.host.adopt(globalThis.f);
    )"));
    REQUIRE(host.heldCount() == 1);

    host.releaseAll();

    // The wrapper owns the instance on its own, so reading through it must not raise and the
    // override must still answer.
    REQUIRE_NOTHROW(engine->evalScript(String::newString("globalThis.v2 = globalThis.f.value();")));
    REQUIRE(evalStr(*engine, "String(globalThis.v2)") == "18");
    CHECK(SharedTramp::s_alive == 1);

    engine->evalScript(String::newString("globalThis.f = null;"));
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 3b. Both sides hold the instance
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: both sides hold and both reach the override") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(7);
        globalThis.host.adopt(globalThis.f);
        globalThis.jsValue = globalThis.f.value();
        globalThis.claimed = globalThis.f.selfClaimed();
    )"));

    // Script side: the wrapper answers while C++ also holds a reference.
    REQUIRE(evalStr(*engine, "String(globalThis.jsValue)") == "14");
    // C++ side: the same instance through the handed-out reference reaches the override.
    REQUIRE(dispatched(*engine, [&]() { return host.firstValue(); }) == 14);
    CHECK(host.firstOwners() == 1);
    // The reference the instance derives for itself is the same live pair.
    CHECK(evalStr(*engine, "String(globalThis.claimed)") == "true");
    CHECK(SharedTramp::s_alive == 1);

    // Script drops its reference while C++ still holds one: nothing is freed and the override stays
    // reachable, which is the cell that used to read a collected wrapper.
    engine->evalScript(String::newString("globalThis.f = null;"));
    runFullGc(*engine);
    CHECK(dispatched(*engine, [&]() { return host.firstValue(); }) == 14);
    CHECK(SharedTramp::s_alive == 1);

    host.releaseAll();
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 4. One keep-alive per payload
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: repeated passes share one block") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(3);
        globalThis.host.adopt(globalThis.f);
        globalThis.host.adopt(globalThis.f);
        globalThis.host.adopt(globalThis.f);
        globalThis.f = null;
    )"));

    REQUIRE(host.heldCount() == 3);
    // Three references built on one block. A fresh block per pass would leave each entry at one.
    REQUIRE(host.firstOwners() == 3);

    runFullGc(*engine);
    REQUIRE(dispatched(*engine, [&]() { return host.firstValue(); }) == 6);

    host.releaseAll();
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 5. shared_from_this availability
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: shared_from_this before and after the first pass") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(5);
        globalThis.w1 = globalThis.f.selfClaimed();
        globalThis.host.adopt(globalThis.f);
        globalThis.w2 = globalThis.f.selfClaimed();
        globalThis.f.cacheSelf();
        globalThis.f = null;
    )"));

    // Before the first pass to C++ the owner block has not registered the enable_shared_from_this
    // hook, so the call throws.
    REQUIRE(evalStr(*engine, "String(globalThis.w1)") == "false");
    // After the pass the keep-alive block owns the registration, so references the instance derives
    // itself also keep the wrapper alive.
    REQUIRE(evalStr(*engine, "String(globalThis.w2)") == "true");
    REQUIRE(host.firstOwners() == 2);
    REQUIRE_FALSE(g_selfRefs.empty());

    runFullGc(*engine);
    // The only reference that keeps the pair alive now is the one the instance derived itself.
    REQUIRE(dispatched(*engine, [&]() { return g_selfRefs.front()->value(); }) == 10);
    CHECK(SharedTramp::s_alive == 1);

    g_selfRefs.clear();
    host.releaseAll();
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: shared_from_this recovers after a new pass") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.f = new MyShared(4);
        globalThis.host.adopt(globalThis.f);
    )"));
    host.releaseAll();
    runFullGc(*engine);

    // After the keep-alive is gone the registration has expired, even though the wrapper keeps the
    // instance alive.
    REQUIRE(SharedTramp::s_alive == 1);
    REQUIRE(evalStr(*engine, "String(globalThis.f.selfClaimed())") == "false");

    engine->evalScript(String::newString("globalThis.host.adopt(globalThis.f); globalThis.f = null;"));
    REQUIRE(host.heldCount() == 1);
    REQUIRE(host.firstOwners() == 1);

    // A new pass registers again, and the override is reachable through it.
    runFullGc(*engine);
    REQUIRE(dispatched(*engine, [&]() { return host.firstValue(); }) == 8);
    CHECK(SharedTramp::s_alive == 1);

    host.releaseAll();
    runFullGc(*engine);
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 6. Engine teardown with a live C++ reference
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: engine dies while C++ holds the reference") {
    auto code = jspp_test::spawnSelfChild("SharedTramp: child - engine dies with a live reference");

    // The child survives releasing the last reference after the engine is gone.
    REQUIRE(code == 0);
}

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: child - engine dies with a live reference") {
    using namespace jspp;

    if (!jspp_test::inChildProcess()) {
        SUCCEED("runs only in the dedicated child process");
        return;
    }

    SharedTramp::resetCounters();
    SharedHost host;
    {
        EngineScope scope{engine.get()};
        registerAll(*engine);
        mountHost(*engine, host);

        engine->evalScript(String::newString(kScriptSetup));
        engine->evalScript(String::newString(R"(
            globalThis.f = new MyShared(7);
            globalThis.host.adopt(globalThis.f);
            globalThis.f = null;
        )"));
        REQUIRE(host.heldCount() == 1);
    }

    // Destroy the engine while the host still holds the reference. The keep-alive handle is a
    // tracked handle, so the destruction loop releases its script side first.
    engine.reset();
    REQUIRE(SharedTramp::s_alive == 1);

    // A call through the retained reference must fall back instead of touching the freed runtime:
    // the override lookup sees no engine, and the pure virtual reports the missing implementation.
    CHECK_THROWS_AS(host.firstValue(), jspp::Exception);

    // The keep-alive block dies after the engine is gone: its deleter must skip the released handle
    // and drop only its owner reference.
    host.releaseAll();
    CHECK(SharedTramp::s_alive == 0);
    CHECK(SharedTramp::s_destroyed == 1);
}

// ===========================================================================
// 7. Conversion guards
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: null argument converts to an empty reference") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString("globalThis.host.adopt(null);"));

    // null and undefined convert to an empty reference instead of raising.
    REQUIRE(host.heldCount() == 1);
    REQUIRE(host.firstOwners() == 0);
    CHECK(host.firstValue() == -1);
}

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: unique holder reports no shared owner") {
    using namespace jspp;
    SharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    // sharedOf converts its argument to std::shared_ptr<UniqueTramp>, which is the request a host
    // would make. A unique holder has no shared owner to alias, so the request is reported rather
    // than answered with a borrowed reference that cannot carry a keep-alive.
    engine->evalScript(String::newString(R"(
        globalThis.u = new UniqueTramp();
        globalThis.ok = 'unset';
        globalThis.err = 'none';
        try {
            globalThis.ok = sharedOf(globalThis.u);
        } catch (e) {
            globalThis.err = String(e.message);
        }
    )"));
    CHECK(evalStr(*engine, "globalThis.err") == "Underlying C++ object is not managed by std::shared_ptr");
    CHECK(evalStr(*engine, "String(globalThis.ok)") == "unset");

    // The rejected conversion left the instance under script ownership.
    CHECK(evalStr(*engine, "String(typeof globalThis.u)") == "object");
    engine->evalScript(String::newString("globalThis.u = null;"));
    runFullGc(*engine);
}

// ===========================================================================
// 8. Declared shared holder without enable_shared_from_this
// ===========================================================================

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: declared shared holder without esft") {
    using namespace jspp;
    PlainSharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.p = new MyPlainDefault(7);
        globalThis.host.adoptPlain(globalThis.p);
        globalThis.host.adoptInterface(globalThis.p);
        globalThis.p = null;
    )"));

    // C++ holds a reference of the trampoline type and one of the interface type. The keep-alive
    // block pins the wrapper, so the override stays reachable after the script drops its reference.
    runFullGc(*engine);
    REQUIRE(dispatched(*engine, [&]() { return host.plainValue(); }) == 14);
    REQUIRE(dispatched(*engine, [&]() { return host.ifaceFirstValue(); }) == 14);
    CHECK(PlainSharedTramp::s_alive == 1);
    CHECK(PlainSharedTramp::s_destroyed == 0);

    host.releasePlain();
    host.releaseIfaces();
    runFullGc(*engine);
    CHECK(PlainSharedTramp::s_alive == 0);
    CHECK(PlainSharedTramp::s_destroyed == 1);
}

TEST_CASE_METHOD(SharedTrampFixture, "SharedTramp: declared holder factory and shared_ptr return") {
    using namespace jspp;
    PlainSharedTramp::resetCounters();

    SharedHost  host;
    EngineScope scope{engine.get()};
    registerAll(*engine);
    mountHost(*engine, host);

    engine->evalScript(String::newString(kScriptSetup));
    engine->evalScript(String::newString(R"(
        globalThis.b = new MyPlainFactory(5);
        globalThis.b.marker = 'dyn';
        globalThis.host.adoptPlain(globalThis.b);
        globalThis.r = globalThis.host.plainRef();
        globalThis.same = globalThis.r === globalThis.b;
        globalThis.mark = globalThis.r.marker;
        globalThis.err = 'none';
        try { takePlain(globalThis.b); globalThis.err = 'no-throw'; }
        catch (e) {
            globalThis.err = String(e.message).indexOf('Cannot transfer ownership') !== -1 ? 'rejected' : 'other';
        }
        globalThis.alive = globalThis.b.$isDestroyed();
    )"));

    // The factory block is the shared carrier, and the shared_ptr return reuses the bound wrapper.
    REQUIRE(evalStr(*engine, "String(globalThis.same)") == "true");
    REQUIRE(evalStr(*engine, "globalThis.mark") == "dyn");
    // The carrier is shared, so a unique transfer must be reported instead of releasing the object.
    REQUIRE(evalStr(*engine, "globalThis.err") == "rejected");
    REQUIRE(evalStr(*engine, "String(globalThis.alive)") == "false");

    // C++ release leaves the wrapper owning the instance, so the returned reference stays usable.
    host.releasePlain();
    engine->evalScript(String::newString("globalThis.v2 = globalThis.r.value();"));
    REQUIRE(evalStr(*engine, "String(globalThis.v2)") == "15");
    CHECK(PlainSharedTramp::s_alive == 1);

    engine->evalScript(String::newString("globalThis.b = null; globalThis.r = null;"));
    runFullGc(*engine);
    CHECK(PlainSharedTramp::s_alive == 0);
    CHECK(PlainSharedTramp::s_destroyed == 1);
}
