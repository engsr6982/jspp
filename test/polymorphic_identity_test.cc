// Polymorphic wrapper identity test suite.
//
// A C++ value crosses into script under a static type whose registered class differs
// from the object's dynamic class. resolveCastSource then reports the dynamic class
// and its most-derived address, and the copy and move return policies build a fresh
// object for the wrapper's holder. The wrapper carries both: the holder is the
// deletion path, and the recorded most-derived address feeds every type view that is
// not the holder's own element type.
//
// The invariant under test is that those two address the same object. A wrapper
// created by a copy or a move resolves every view -- the element type, the dynamic
// class, and any class reachable along the meta chain -- inside the new object.
//
// Cases:
// 1. kCopy with a downcast hit: the element-type view and the dynamic-class view both
//    address the clone, and a derived-class member write leaves the source untouched.
// 2. kMove with a downcast hit: the same identity through the move clone constructor.
// 3. kCopy with no downcast (dynamic class unregistered): the sliced copy is the
//    holder, and the base-class view along the meta chain stays inside it.
// 4. kMove with no downcast: the moved object is the holder, and the base-class view
//    along the meta chain stays inside it.
// 5. Source destroyed after the wrapper was created: reads through the meta chain
//    stay inside the copy. Under address sanitizer these are use-after-free checks.
// 6. clone(): the copy is the object the clone governs, both views address it, and the
//    dynamic class survives the copy. Under address sanitizer, addressing a copy that
//    was sliced to the element type as the dynamic class is an out-of-bounds access.

#include "catch2/catch_test_macros.hpp"

#include "jspp/Jspp.h"
#include "jspp/binding/BindingUtils.h"
#include "jspp/binding/MetaBuilder.h"
#include "jspp/binding/ReturnValuePolicy.h"
#include "jspp/binding/TypeConverter.h"
#include "jspp/core/Engine.h"
#include "jspp/core/EngineScope.h"
#include "jspp/core/InstancePayload.h"

#include <memory>
#include <string>

namespace {

using namespace jspp;
using namespace jspp::binding;

// ============================================================================
// Test types
// ============================================================================

// Registered base. Its subobject address equals the derived address because the
// hierarchy is single-inheritance, which makes aliasing observable by comparison.
class IdentBase {
public:
    virtual ~IdentBase() = default;
    virtual int marker() const { return 0; }

    int shared = 1000;
};

// Registered derived: a downcast hit when handed over as IdentBase.
class IdentMiddle : public IdentBase {
public:
    int marker() const override { return 1; }

    int  own = 2000;
    void bumpOwn() { ++own; }
};

// Never registered: resolveCastSource falls back to the static type, so a wrapper
// built from this object is a sliced copy with no downcast flag.
class IdentLeaf : public IdentMiddle {
public:
    int marker() const override { return 2; }

    int extra = 3000;
};

// ============================================================================
// Metas (file-level static: metas are stored by address)
// ============================================================================

static auto const kIdentBaseMeta =
    binding::defClass<IdentBase>("IdentBase").ctor<>().prop("shared", &IdentBase::shared).build();

static auto const kIdentMiddleMeta = binding::defClass<IdentMiddle>("IdentMiddle")
                                         .ctor<>()
                                         .inherit<IdentBase>(kIdentBaseMeta)
                                         .prop("own", &IdentMiddle::own)
                                         .method("bumpOwn", &IdentMiddle::bumpOwn)
                                         .build();

struct PolymorphicIdentityFixture {
    std::unique_ptr<Engine> engine;
    IdentMiddle             source;

    PolymorphicIdentityFixture() : engine(std::make_unique<Engine>()) {
        EngineScope scope{engine.get()};
        engine->registerClass(kIdentBaseMeta);
        engine->registerClass(kIdentMiddleMeta);
    }

    // Mounts a wrapper into globalThis under the given name.
    void mount(std::string const& name, Local<Value> const& value) {
        engine->globalThis()->set(String::newString(name), value->asObject());
    }

    int readMember(std::string const& expr) {
        return engine->evalScript(String::newString(expr))->asNumber()->getInt32();
    }
};

} // namespace

// ============================================================================
// 1. kCopy with a downcast hit
// ============================================================================

TEST_CASE_METHOD(PolymorphicIdentityFixture, "PolymorphicIdentity: kCopy downcast wraps the clone") {
    EngineScope scope{engine.get()};

    IdentBase&  asBase  = source;
    auto const  js      = binding::toJs(asBase, ReturnValuePolicy::kCopy, {});
    auto const* payload = engine->getInstancePayload(js->asObject());
    REQUIRE(payload != nullptr);

    // The element-type view resolves through the holder, so it already named the clone.
    auto* const cloneBase = payload->unwrap<IdentBase>();
    CHECK(cloneBase != nullptr);
    CHECK(static_cast<void*>(cloneBase) != static_cast<void*>(&source));

    // The dynamic-class view resolves through the meta chain. It has to name the very
    // same clone object, not the source the copy was made from.
    auto* const cloneMiddle = payload->unwrap<IdentMiddle>();
    REQUIRE(cloneMiddle != nullptr);
    CHECK(static_cast<void*>(cloneMiddle) == static_cast<void*>(cloneBase));
    CHECK(static_cast<void*>(cloneMiddle) != static_cast<void*>(&source));

    // Mutating the source afterwards must not show through either view.
    source.shared = 55;
    source.own    = 66;
    CHECK(payload->unwrap<IdentBase>()->shared == 1000);
    CHECK(payload->unwrap<IdentMiddle>()->own == 2000);

    // A member write bound on the dynamic class goes to the clone.
    mount("w", js);
    REQUIRE(readMember("w.bumpOwn(), w.own") == 2001);
    CHECK(source.own == 66);
    CHECK(readMember("w.shared") == 1000);
}

// ============================================================================
// 2. kMove with a downcast hit
// ============================================================================

TEST_CASE_METHOD(PolymorphicIdentityFixture, "PolymorphicIdentity: kMove downcast wraps the moved object") {
    EngineScope scope{engine.get()};

    IdentBase&  asBase  = source;
    auto const  js      = binding::toJs(asBase, ReturnValuePolicy::kMove, {});
    auto const* payload = engine->getInstancePayload(js->asObject());
    REQUIRE(payload != nullptr);

    // The move clone constructor builds a new object; both views must address it.
    auto* const movedBase   = payload->unwrap<IdentBase>();
    auto* const movedMiddle = payload->unwrap<IdentMiddle>();
    REQUIRE(movedBase != nullptr);
    REQUIRE(movedMiddle != nullptr);
    CHECK(static_cast<void*>(movedMiddle) == static_cast<void*>(movedBase));
    CHECK(static_cast<void*>(movedMiddle) != static_cast<void*>(&source));

    mount("w", js);
    REQUIRE(readMember("w.bumpOwn(), w.own") == 2001);
}

// ============================================================================
// 3. kCopy with no downcast (dynamic class not registered)
// ============================================================================

TEST_CASE_METHOD(PolymorphicIdentityFixture, "PolymorphicIdentity: kCopy without a downcast wraps the sliced copy") {
    EngineScope scope{engine.get()};

    IdentLeaf leaf;
    leaf.own = 2222;

    // IdentLeaf has no registered class, so resolution keeps the static type and the
    // wrapper holds a sliced IdentMiddle copy.
    IdentMiddle& asMiddle = leaf;
    auto const   js       = binding::toJs(asMiddle, ReturnValuePolicy::kCopy, {});
    auto const*  payload  = engine->getInstancePayload(js->asObject());
    REQUIRE(payload != nullptr);

    auto* const copyMiddle = payload->unwrap<IdentMiddle>();
    REQUIRE(copyMiddle != nullptr);
    CHECK(static_cast<void*>(copyMiddle) != static_cast<void*>(&leaf));

    // The base view resolves along the meta chain from the recorded address.
    auto* const copyBase = payload->unwrap<IdentBase>();
    REQUIRE(copyBase != nullptr);
    CHECK(static_cast<void*>(copyBase) == static_cast<void*>(copyMiddle));
    CHECK(static_cast<void*>(copyBase) != static_cast<void*>(&leaf));

    // Writes through the base view land inside the copy.
    copyBase->shared = 7;
    CHECK(leaf.shared == 1000);
    CHECK(copyMiddle->own == 2222);
}

// ============================================================================
// 4. kMove with no downcast (dynamic class not registered)
// ============================================================================

TEST_CASE_METHOD(PolymorphicIdentityFixture, "PolymorphicIdentity: kMove without a downcast wraps the moved object") {
    EngineScope scope{engine.get()};

    IdentLeaf leaf;
    leaf.shared = 1111;
    leaf.own    = 2222;

    // IdentLeaf has no registered class, so resolution keeps the static type and the
    // wrapper holds a moved IdentMiddle object.
    IdentMiddle& asMiddle = leaf;
    auto const   js       = binding::toJs(asMiddle, ReturnValuePolicy::kMove, {});
    auto const*  payload  = engine->getInstancePayload(js->asObject());
    REQUIRE(payload != nullptr);

    auto* const movedMiddle = payload->unwrap<IdentMiddle>();
    REQUIRE(movedMiddle != nullptr);
    CHECK(static_cast<void*>(movedMiddle) != static_cast<void*>(&leaf));

    auto* const movedBase = payload->unwrap<IdentBase>();
    REQUIRE(movedBase != nullptr);
    CHECK(static_cast<void*>(movedBase) == static_cast<void*>(movedMiddle));
    CHECK(static_cast<void*>(movedBase) != static_cast<void*>(&leaf));
    CHECK(movedMiddle->own == 2222);

    movedBase->shared = 7;
    CHECK(leaf.shared == 1111);
    CHECK(movedBase->shared == 7);
}

// ============================================================================
// 5. Source destroyed after the wrapper was created
// ============================================================================

TEST_CASE_METHOD(PolymorphicIdentityFixture, "PolymorphicIdentity: copy view stays valid after the source dies") {
    EngineScope scope{engine.get()};

    auto heap = std::make_unique<IdentMiddle>();
    heap->own = 4242;

    IdentBase&  asBase  = *heap;
    auto const  js      = binding::toJs(asBase, ReturnValuePolicy::kCopy, {});
    auto const* payload = engine->getInstancePayload(js->asObject());
    REQUIRE(payload != nullptr);

    mount("w", js);
    heap.reset();

    // Every read below lands inside the copy; under address sanitizer these are
    // use-after-free checks.
    CHECK(payload->unwrap<IdentMiddle>()->own == 4242);
    CHECK(payload->unwrap<IdentBase>()->shared == 1000);
    REQUIRE(readMember("w.own") == 4242);
    REQUIRE(readMember("w.bumpOwn(), w.own") == 4243);
}

// ============================================================================
// 6. clone()
// ============================================================================

TEST_CASE_METHOD(PolymorphicIdentityFixture, "PolymorphicIdentity: clone keeps its views inside the copy") {
    EngineScope scope{engine.get()};
    source.own = 2525;

    // Downcast wrapper: meta_ describes IdentMiddle while the holder's element type is
    // IdentBase. The clone keeps the dynamic class and resolves both views inside it.
    {
        IdentBase&  asBase  = source;
        auto const  js      = binding::toJs(asBase, ReturnValuePolicy::kReference, {});
        auto const* payload = engine->getInstancePayload(js->asObject());
        REQUIRE(payload != nullptr);

        auto const clone = payload->getHolder().clone();
        REQUIRE(clone != nullptr);

        auto* baseView = static_cast<IdentBase*>(clone->cast(typeid(IdentBase)));
        auto* midView  = static_cast<IdentMiddle*>(clone->cast(typeid(IdentMiddle)));
        REQUIRE(baseView != nullptr);
        REQUIRE(midView != nullptr);

        // Single inheritance: both views address one object, and it is not the source.
        CHECK(static_cast<void*>(midView) == static_cast<void*>(baseView));
        CHECK(static_cast<void*>(midView) != static_cast<void*>(&source));
        CHECK(midView->own == 2525);

        // Writes through the dynamic-class view land inside the clone; under address
        // sanitizer a copy sliced to the element type would be read past its end here.
        midView->bumpOwn();
        CHECK(midView->own == 2526);
        CHECK(source.own == 2525);
    }

    // Non-downcast wrapper: meta_ matches the element type, so the plain copy is the whole
    // object and both views resolve inside it.
    {
        IdentMiddle& asMiddle = source;
        auto const   js       = binding::toJs(asMiddle, ReturnValuePolicy::kReference, {});
        auto const*  payload  = engine->getInstancePayload(js->asObject());
        REQUIRE(payload != nullptr);

        auto const clone = payload->getHolder().clone();
        REQUIRE(clone != nullptr);

        auto* baseView = static_cast<IdentBase*>(clone->cast(typeid(IdentBase)));
        auto* midView  = static_cast<IdentMiddle*>(clone->cast(typeid(IdentMiddle)));
        REQUIRE(baseView != nullptr);
        REQUIRE(midView != nullptr);

        CHECK(static_cast<void*>(midView) == static_cast<void*>(baseView));
        CHECK(static_cast<void*>(midView) != static_cast<void*>(&source));

        midView->bumpOwn();
        CHECK(midView->own == 2526);
        CHECK(source.own == 2525);
    }
}
