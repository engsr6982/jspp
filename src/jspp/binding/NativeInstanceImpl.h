#pragma once
#include "jspp/core/MetaInfo.h"
#include "jspp/core/NativeInstance.h"
#include "jspp/core/Trampoline.h"

#include "ReturnValuePolicy.h"
#include "traits/Polymorphic.h"
#include "traits/TypeTraits.h"

#include <concepts>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <typeindex>


namespace jspp::binding {
namespace traits {

/**
 * 只能以非拥有方式暴露给 JS 的类型。
 *
 * 适用于无法在任意 TU 中完成析构、拷贝或移动的类型, 例如析构函数定义在实现文件里的
 * pImpl 类。std::is_destructible 这类 trait 只检查声明是否可用, 判断不出这一点,
 * 因此需要在这里显式声明。
 *
 * 特化为 true 之后, jspp 不为该类型实例化任何所有权路径: 承载实例固定为非拥有引用,
 * 类型元信息里也不生成克隆构造函数与克隆析构函数。
 */
template <typename T>
constexpr bool isReferenceOnlyType = false;

} // namespace traits

/**
 * Owns pointer ownership and manages the lifecycle of large objects (internally uses secondary heap allocation)
 *
 * @tparam The actual C++ type (e.g., MyClass)
 * @tparam The actual way the Holder is held (e.g., T*, std::unique_ptr<T>, std::shared_ptr<T>)
 */
template <typename T, typename Holder>
class PointerNativeInstance final : public NativeInstance {
public:
    using ElementType = typename std::pointer_traits<Holder>::element_type;

    // Only a trampoline held through std::shared_ptr can hand out a reference that keeps the script
    // wrapper alive.
    static constexpr bool kKeepAliveCapable = is_trampoline_v<ElementType> && traits::is_shared_ptr_v<Holder>;

    Holder value_;

    /**
     * @brief Address of the object the holder owns.
     *
     * cast() offsets from it. Null means the object is gone. After an ownership transfer the value
     * stays until the trampoline reports that the object was destroyed.
     */
    void* most_derived_ptr_;

    // Weak handle to the control block that holds the script reference. Repeated conversions reuse
    // the same block, so the registration with enable_shared_from_this happens once.
    std::weak_ptr<ElementType> keepAlive_{};

    /// 父实例, 不持有 (kReferenceInternal 成员包装器), 见 NativeInstance::linkParent
    NativeInstance const* linkedParent_{nullptr};

    explicit PointerNativeInstance(ClassMeta const* meta, Holder value, void* most_derived_ptr)
    : NativeInstance(meta),
      value_(std::move(value)),
      most_derived_ptr_(most_derived_ptr) {}

    ~PointerNativeInstance() override { unlinkTrampoline(); }

    std::type_index type_id() const override { return std::type_index(typeid(std::remove_cv_t<ElementType>)); }

    enable_trampoline* get_trampoline() const override {
        if constexpr (is_trampoline_v<ElementType>) {
            return static_cast<enable_trampoline*>(get_raw_ptr());
        } else {
            return nullptr;
        }
    }

    void linkParent(NativeInstance const* parent) noexcept override { linkedParent_ = parent; }

    bool is_expired() const override {
        // 父实例已失效时, 子实例同样失效 (错误路径)
        if (linkedParent_ != nullptr && linkedParent_->is_expired()) [[unlikely]] {
            return true;
        }
        return most_derived_ptr_ == nullptr;
    }

    void invalidate() override {
        most_derived_ptr_ = nullptr;
        linkedParent_     = nullptr;
        keepAlive_.reset();
        if constexpr (traits::is_std_smart_pointer<Holder>) {
            value_.reset();
        } else {
            value_ = nullptr;
        }
    }

    bool is_const() const override { return std::is_const_v<ElementType>; }

    void* release_ownership() override {
        if constexpr (traits::is_unique_ptr_v<Holder>) {
            // A repeated transfer keeps the borrowed state; the failed attempt must not invalidate
            // the object that C++ still owns.
            if (value_ == nullptr) {
                return nullptr;
            }
            // Read the trampoline before the release. The address is kept only when a trampoline can
            // report the destruction of the object.
            auto* trampoline = get_trampoline();
            if (trampoline != nullptr) {
                trampoline->pinScriptThis();
            } else {
                most_derived_ptr_ = nullptr;
            }
            // Explicitly discard const, with the outer TypeConverter responsible for safety checks
            void* raw = const_cast<void*>(static_cast<const void*>(value_.release()));
            return raw;
        } else {
            return nullptr; // shared_ptr or raw_ptr is not allowed to release ownership
        }
    }

    void* cast(std::type_index target_type) const override {
        // If the requested type happens to be the statically declared type held by
        // the smart pointer (for example, Base2). Directly return the underlying raw pointer,
        // because the smart pointer knows its exact Base2 address and does not need to calculate it.
        if (target_type == std::type_index(typeid(std::remove_cv_t<ElementType>))) {
            return const_cast<void*>(static_cast<const void*>(get_raw_ptr()));
        }

        // If the request is for the polymorphic real type (Derived) or another base class (Base1)
        // It is necessary to start from the polymorphic base address (most_derived_ptr_) and use
        //  the Meta chain to safely perform C castTo offset
        if (meta_) {
            return meta_->castTo(most_derived_ptr_, target_type);
        }
        return nullptr;
    }

    std::shared_ptr<void> get_shared_ptr() const override {
        if constexpr (traits::is_shared_ptr_v<Holder>) {
            return value_;
        }
        return nullptr;
    }

    /**
     * @brief A reference to the object that also keeps the script wrapper alive.
     *
     * The reference owns a second control block. That block holds a copy of value_ and a strong
     * handle to the wrapper, never frees the object, and releases the handle before the copy when it
     * dies. Repeated conversions return the same block.
     *
     * Null when no wrapper is bound or the engine is being destroyed. The caller then aliases
     * get_shared_ptr().
     */
    std::shared_ptr<void> acquire_keep_alive() override {
        if constexpr (!kKeepAliveCapable) {
            return nullptr;
        } else {
            if (!value_) {
                return nullptr;
            }
            if (auto cached = keepAlive_.lock()) {
                return std::static_pointer_cast<void>(cached);
            }
            auto* trampoline = get_trampoline();
            auto  thisGlobal = trampoline != nullptr ? trampoline->getThisGlobal() : nullptr;
            if (thisGlobal == nullptr) {
                return nullptr; // no live script object to hold: the caller aliases get_shared_ptr()
            }

            auto state       = std::make_shared<KeepAliveState>();
            state->owner     = value_;
            state->scriptPin = std::move(thisGlobal);

            // The block never frees the object; it holds an alias of value_. Built from ElementType*,
            // it also registers itself with enable_shared_from_this.
            auto block = std::shared_ptr<ElementType>(get_raw_ptr(), [state](ElementType*) { state->release(); });
            keepAlive_ = block;
            return std::static_pointer_cast<void>(block);
        }
    }

    std::unique_ptr<NativeInstance> clone() const override {
        if constexpr (std::is_copy_constructible_v<ElementType>) {
            if (get_raw_ptr() != nullptr) {
                // A downcast wrapper carries the dynamic class in meta_ while ElementType
                // stays the static one, so the clone is rebuilt through the meta's clone
                // constructor. The recorded address follows the new object either way.
                std::type_index const elementKey(typeid(std::remove_cv_t<ElementType>));
                if (meta_ != nullptr && meta_->typeId_ != elementKey) {
                    auto const copyClone = meta_->instanceMeta_.copyCloneCtor_;
                    if (!copyClone) [[unlikely]] {
                        throw std::logic_error("Polymorphic type '" + meta_->name_ + "' is not copy constructible");
                    }
                    void* cloned = copyClone(most_derived_ptr_);
                    void* base   = meta_->castTo(cloned, elementKey);
                    if (!base) [[unlikely]] {
                        if (auto dtor = meta_->instanceMeta_.cloneDestructor_) {
                            dtor(cloned); // free the cloned object
                        }
                        throw std::logic_error("Failed to upcast cloned polymorphic object to base type");
                    }
                    return std::make_unique<PointerNativeInstance<ElementType, std::unique_ptr<ElementType>>>(
                        meta_,
                        std::unique_ptr<ElementType>(static_cast<ElementType*>(base)),
                        cloned
                    );
                }

                auto  copy        = std::make_unique<ElementType>(*get_raw_ptr());
                auto* copyAddress = copy.get();
                return std::make_unique<PointerNativeInstance<ElementType, std::unique_ptr<ElementType>>>(
                    meta_,
                    std::move(copy),
                    const_cast<void*>(static_cast<void const*>(copyAddress))
                );
            }
        }
        [[unlikely]] throw std::logic_error("Object is not copy constructible");
    }

    bool is_owned() const override { return traits::is_unique_ptr_v<Holder> || traits::is_shared_ptr_v<Holder>; }

private:
    /**
     * @brief What a keep-alive block holds.
     *
     * A stored deleter is const and cannot reset its own captures. The state is held through a
     * shared_ptr so the deleter can still call the release.
     */
    struct KeepAliveState {
        std::shared_ptr<void>                  owner;
        std::shared_ptr<TrackedGlobal<Object>> scriptPin;

        void release() {
            // Release the script reference first. The owner alias may be the last one, and the
            // instance must not be destroyed while a wrapper handle is still being released.
            scriptPin.reset();
            owner.reset();
        }
    };

    ElementType* get_raw_ptr() const {
        if (most_derived_ptr_ == nullptr) {
            return nullptr;
        }
        // An empty holder means ownership was transferred; the address then comes from the
        // most-derived pointer through the cast table.
        if constexpr (std::is_pointer_v<Holder>) {
            if (value_ != nullptr) {
                return value_;
            }
        } else if (value_) {
            return value_.get();
        }
        if (meta_ == nullptr) {
            return static_cast<ElementType*>(most_derived_ptr_);
        }
        return static_cast<ElementType*>(
            meta_->castTo(most_derived_ptr_, std::type_index(typeid(std::remove_cv_t<ElementType>)))
        );
    }
};


static constexpr size_t kInlineSizeThreshold = 64; // bytes

template <typename T>
constexpr bool isInlineOptimizable_v = !std::is_pointer_v<T> &&           //
                                       !std::is_reference_v<T> &&         //
                                       !std::is_polymorphic_v<T> &&       //
                                       std::is_copy_constructible_v<T> && //
                                       std::is_move_constructible_v<T> && //
                                       std::is_destructible_v<T> &&       //
                                       (sizeof(T) <= kInlineSizeThreshold);


/**
 * Small object optimization, inline allocation of heap memory,
 * reducing the overhead of secondary heap memory allocation and memory fragmentation
 */
template <typename T>
class ValueNativeInstance final : public NativeInstance {
public:
    static_assert(isInlineOptimizable_v<T>, "ValueNativeInstance only supports small copyable types");

    T value_;

    template <typename... Args>
        requires std::constructible_from<T, Args...>
    explicit ValueNativeInstance(ClassMeta const* meta, Args&&... args)
    : NativeInstance(meta),
      value_(std::forward<Args>(args)...) {}

    explicit ValueNativeInstance(ClassMeta const* meta, T&& mv) : NativeInstance(meta), value_(std::move(mv)) {}

    ~ValueNativeInstance() override = default;

    std::type_index type_id() const override { return std::type_index(typeid(std::remove_cv_t<T>)); }
    bool            is_expired() const override { return false; }
    void            invalidate() override { /* Value types cannot expire prematurely */ }
    bool            is_const() const override { return std::is_const_v<T>; }
    bool            is_owned() const override { return true; }

    void* cast(std::type_index target_type) const override {
        void* self_ptr = const_cast<void*>(static_cast<const void*>(&value_));

        if (target_type == std::type_index(typeid(std::remove_cv_t<T>))) {
            return self_ptr;
        }

        if (meta_) {
            return meta_->castTo(self_ptr, target_type);
        }
        return nullptr;
    }

    void* release_ownership() override {
        // Value types are not allowed to release control, otherwise memory will be dangling
        return nullptr;
    }

    std::unique_ptr<NativeInstance> clone() const override {
        return std::make_unique<ValueNativeInstance<T>>(meta_, value_);
    }
};

namespace traits::detail {

template <typename U>
struct ElementTypeExtractor {
    using NoRef = std::remove_reference_t<U>;   // const T& -> const T
    using type  = std::remove_pointer_t<NoRef>; // const T* -> const T
};

template <typename U>
    requires traits::is_unique_ptr_v<U> || traits::is_shared_ptr_v<U>
struct ElementTypeExtractor<U> {
    using type = typename std::remove_reference_t<U>::element_type;
};

} // namespace traits::detail

namespace factory {

namespace {

template <typename T>
consteval void assert_enable_shared_from_this() {
    using trait = traits::EnableSharedFromThisTraits<T>;
    if constexpr (trait::declares_esft) {
        static_assert(
            trait::esft_reachable,
            "T inherits enable_shared_from_this but the base is not publicly "
            "reachable (private/protected inheritance, ambiguous base, etc.). "
            "The standard library cannot initialize weak_this; "
            "shared_from_this() will throw bad_weak_ptr across the engine "
            "boundary. Make the inheritance public and unambiguous, or drop "
            "enable_shared_from_this."
        );
    }
}

} // namespace

/**
 * @brief Generate the underlying NativeInstance instance based on the given
 *        C++ value, strategy, and the type after resolution
 */
template <typename T>
std::unique_ptr<NativeInstance>
newNativeInstanceImpl(T&& value, ReturnValuePolicy policy, traits::detail::ResolvedCastSource const& resolved) {
    using BaseT = std::remove_reference_t<T>;

    if constexpr (
        traits::isReferenceOnlyType<std::remove_cv_t<typename traits::detail::ElementTypeExtractor<T>::type>>
    ) {
        static_assert(
            std::is_pointer_v<BaseT> || std::is_lvalue_reference_v<T>,
            "A reference-only type must be passed by pointer or lvalue reference"
        );
        auto* ptr = const_cast<void*>(resolved.ptr);
        if constexpr (std::is_pointer_v<BaseT>) {
            if (!value) return nullptr;
        }
        using Elem = std::remove_cv_t<typename traits::detail::ElementTypeExtractor<T>::type>;
        return std::make_unique<PointerNativeInstance<Elem, Elem*>>(resolved.meta, static_cast<Elem*>(ptr), ptr);
    } else {

        using ElementType = typename traits::detail::ElementTypeExtractor<T>::type;
        // 拷贝/移动创建独立副本：副本不继承源的 const 语义（const 是源对象的属性），
        // 引用类策略（kReference 系列）仍保留 const。
        using CopyElementT = std::remove_const_t<ElementType>;

        // The most-derived address of the source object.
        auto* sourcePtr = const_cast<void*>(resolved.ptr);

        // Helper creator, automatically deduces Holder type. mostDerivedPtr addresses the
        // object the holder governs, which is sourcePtr except on the copy and move paths.
        auto createImpl = [&](auto&& holder, void* mostDerivedPtr) {
            using HolderT      = std::decay_t<decltype(holder)>;
            using InstElementT = typename std::pointer_traits<HolderT>::element_type;
            return std::make_unique<PointerNativeInstance<InstElementT, HolderT>>(
                resolved.meta,
                std::forward<decltype(holder)>(holder),
                mostDerivedPtr
            );
        };

        // ----------------
        // smart pointer
        // ----------------
        if constexpr (traits::is_unique_ptr_v<BaseT>) {
            if (policy == ReturnValuePolicy::kCopy) [[unlikely]] {
                throw std::logic_error("Cannot copy unique_ptr");
            }
            if (!value) {
                return nullptr; // unique_ptr is null
            }
            using trait = traits::EnableSharedFromThisTraits<ElementType>;
            static_assert(!trait::declares_esft, "unique_ptr cannot be used with enable_shared_from_this");
            return createImpl(std::forward<T>(value), sourcePtr);

        } else if constexpr (traits::is_shared_ptr_v<BaseT>) {
            if (!value) {
                return nullptr; // shared_ptr is null
            }
            assert_enable_shared_from_this<ElementType>();
            return createImpl(std::forward<T>(value), sourcePtr);

        } else { // raw pointer
            // Extract raw pointers for constructing Holder
            ElementType* rawPtr = nullptr;
            if constexpr (std::is_pointer_v<BaseT>) {
                rawPtr = value;
                if (!rawPtr) return nullptr;
            } else {
                rawPtr = &value;
            }

            // Handle the ownership and lifecycle of objects according to the strategy
            switch (policy) {
            case ReturnValuePolicy::kCopy:
                // 拷贝会构造副本并最终析构它, 所以整段按"类型是否可拷贝"做编译期门控:
                // 不可拷贝的类型不实例化任何需要析构的代码, 只在真正走到这个分支时报错
                if constexpr (!std::is_copy_constructible_v<CopyElementT>) {
                    [[unlikely]] throw std::logic_error("Object is not copy constructible");
                } else if (resolved.is_downcasted) {
                    auto copy = resolved.meta->instanceMeta_.copyCloneCtor_;
                    if (!copy) [[unlikely]] {
                        throw std::logic_error(
                            "Polymorphic type '" + resolved.meta->name_ + "' is not copy constructible"
                        );
                    }
                    void* cloned = copy(resolved.ptr);
                    // Offset Derived* back to Base* (ElementType*)
                    void* base = resolved.meta->castTo(cloned, typeid(ElementType));
                    if (!base) [[unlikely]] {
                        if (auto dtor = resolved.meta->instanceMeta_.cloneDestructor_) {
                            dtor(cloned); // free the cloned object
                        }
                        throw std::logic_error("Failed to upcast cloned polymorphic object to base type");
                    }
                    ElementType* finalPtr = static_cast<ElementType*>(base);
                    // cloned 来自 copyCloneCtor（new T，可变），const_cast 安全
                    return createImpl(std::unique_ptr<CopyElementT>(const_cast<CopyElementT*>(finalPtr)), cloned);
                } else if constexpr (isInlineOptimizable_v<CopyElementT>) {
                    return std::make_unique<ValueNativeInstance<CopyElementT>>(resolved.meta, *rawPtr); // SOO
                } else {
                    auto  copy        = std::make_unique<CopyElementT>(*rawPtr);
                    auto* copyAddress = copy.get();
                    return createImpl(std::move(copy), static_cast<void*>(copyAddress));
                }

            case ReturnValuePolicy::kMove:
                if (resolved.is_downcasted) {
                    auto move = resolved.meta->instanceMeta_.moveCloneCtor_;
                    if (!move) [[unlikely]] {
                        throw std::logic_error(
                            "Polymorphic type '" + resolved.meta->name_ + "' is not move constructible"
                        );
                    }
                    void* cloned = move(const_cast<void*>(resolved.ptr));
                    // Offset Derived* back to Base* (ElementType*)
                    void* base = resolved.meta->castTo(cloned, typeid(ElementType));
                    if (!base) [[unlikely]] {
                        if (auto dtor = resolved.meta->instanceMeta_.cloneDestructor_) {
                            dtor(cloned); // free the cloned object
                        }
                        throw std::logic_error("Failed to upcast cloned polymorphic object to base type");
                    }
                    ElementType* finalPtr = static_cast<ElementType*>(base);
                    return createImpl(std::unique_ptr<CopyElementT>(const_cast<CopyElementT*>(finalPtr)), cloned);
                }
                // Non-polymorphic type
                if constexpr (isInlineOptimizable_v<CopyElementT>) {
                    return std::make_unique<ValueNativeInstance<CopyElementT>>(
                        resolved.meta,
                        std::move(*rawPtr)
                    ); // SOO
                } else if constexpr (std::is_move_constructible_v<CopyElementT>) {
                    auto  moved        = std::make_unique<CopyElementT>(std::move(*rawPtr));
                    auto* movedAddress = moved.get();
                    return createImpl(std::move(moved), static_cast<void*>(movedAddress));
                } else {
                    [[unlikely]] throw std::logic_error("Object is not move constructible");
                }

            case ReturnValuePolicy::kTakeOwnership:
                if constexpr (std::is_pointer_v<BaseT>) {
                    return createImpl(std::unique_ptr<ElementType>(value), sourcePtr);
                } else {
                    [[unlikely]] throw std::logic_error("Cannot take ownership of non-pointer");
                }

            case ReturnValuePolicy::kReference:
            case ReturnValuePolicy::kReferenceInternal:
            case ReturnValuePolicy::kReferencePersistent:
            case ReturnValuePolicy::kReferenceInternalPersistent: {
                // 瞬态作用域跟踪在 TypeConverter::toJs 中进行（需要 wrapper 引用以保活，
                // 并需要 parent 信息以判定"从瞬态根可达"）
                return createImpl(rawPtr, sourcePtr);
            }

            default:
                [[unlikely]] throw std::logic_error("Unknown return value policy");
            }
        }
    }
}

} // namespace factory


namespace traits {

/// 默认承载方式: 裸指针 / 智能指针 / 值, 按 ReturnValuePolicy 分派
namespace detail {

template <typename T>
struct NativeInstanceFactoryBase {
    template <typename V>
    static std::unique_ptr<NativeInstance>
    create(V&& value, ReturnValuePolicy policy, ResolvedCastSource const& resolved) {
        return factory::newNativeInstanceImpl(std::forward<V>(value), policy, resolved);
    }
};

} // namespace detail

/**
 * Carrier factory, specialized per element type. T* / T& / unique_ptr<T> / shared_ptr<T> all land
 * on NativeInstanceFactory<T>; specializing it changes the carrier of that type, and the primary
 * template keeps the default behavior.
 * Trampoline classes do not go through this factory: their carrier has to report the destruction
 * of the object, and PointerNativeInstance is the only implementation that does. A specialization
 * for a trampoline class is never consulted.
 */
template <typename T>
struct NativeInstanceFactory : detail::NativeInstanceFactoryBase<T> {};

} // namespace traits


namespace factory {

template <typename Holder>
std::unique_ptr<NativeInstance> newNativeInstanceFrom(Holder&& inst) {
    static_assert(
        traits::is_unique_ptr_v<Holder> || traits::is_shared_ptr_v<Holder>,
        "Holder must be a unique_ptr or shared_ptr to a NativeInstance subclass"
    );

    if constexpr (std::is_base_of_v<NativeInstance, Holder>) {
        static_assert(traits::is_unique_ptr_v<Holder>, "Holder must be a unique_ptr to a NativeInstance subclass");
        return std::forward<Holder>(inst);
    } else {
        auto resolve = traits::detail::resolveCastSource(inst.get());
        using Element =
            std::remove_cv_t<typename traits::detail::ElementTypeExtractor<std::remove_cvref_t<Holder>>::type>;
        // Trampoline classes keep a fixed carrier and bypass this factory. See
        // NativeInstanceFactory.
        if constexpr (is_trampoline_v<Element>) {
            return newNativeInstanceImpl(std::forward<Holder>(inst), ReturnValuePolicy::kAutomatic, resolve);
        } else {
            // For smart pointers, the ReturnValuePolicy here has no actual effect.
            return traits::NativeInstanceFactory<traits::RawType_t<Holder>>::create(
                std::forward<Holder>(inst),
                ReturnValuePolicy::kAutomatic,
                resolve
            );
        }
    }
}

/**
 * @brief Constructs T and returns a carrier that holds it as Holder declares.
 * @tparam T The value type to construct.
 * @tparam Holder std::unique_ptr<T> or std::shared_ptr<T>. void keeps the default rule:
 *         std::shared_ptr<T> when T derives enable_shared_from_this, std::unique_ptr<T> otherwise.
 */
template <typename T, typename Holder = void, typename... Args>
std::unique_ptr<NativeInstance> newNativeInstanceFor(Args&&... args)
    requires std::constructible_from<T, Args...> && (!std::is_base_of_v<NativeInstance, T>)
{
    static_assert(
        !std::is_base_of_v<NativeInstance, T>,
        "T is the value type to wrap; use newNativeInstanceFrom for NativeInstance subclasses"
    );
    static_assert(
        std::is_void_v<Holder> || std::is_same_v<Holder, std::unique_ptr<T>>
            || std::is_same_v<Holder, std::shared_ptr<T>>,
        "Holder must be void (default rule), std::unique_ptr<T>, or std::shared_ptr<T>"
    );

    assert_enable_shared_from_this<T>();

    using trait = traits::EnableSharedFromThisTraits<T>;
    static_assert(
        !(traits::is_unique_ptr_v<Holder> && trait::declares_esft),
        "std::unique_ptr cannot be used with enable_shared_from_this; declare std::shared_ptr<T> "
        "as the holder"
    );

    constexpr bool sharedOwner = traits::is_shared_ptr_v<Holder> || (std::is_void_v<Holder> && trait::declares_esft);

    if constexpr (sharedOwner) {
        if constexpr (is_trampoline_v<T> && trait::declares_esft) {
            // The owner block is built through a void pointer so it does not register with
            // enable_shared_from_this. Registration is left to the keep-alive block created at the
            // first std::shared_ptr conversion, and references the class derives from itself then
            // carry the keep-alive. See enable_trampoline for the shared_from_this behavior.
            auto  built = std::make_unique<T>(std::forward<Args>(args)...);
            auto* raw   = built.get();
            // The static_cast to void* is required: a shared_ptr<void> built from a T* still sees the
            // enable_shared_from_this base and claims the slot. Only this block frees the allocation.
            std::shared_ptr<void> owner(static_cast<void*>(raw), [](void* p) { delete static_cast<T*>(p); });
            built.release();
            return newNativeInstanceFrom(std::static_pointer_cast<T>(owner));
        }
        auto inst = std::make_shared<T>(std::forward<Args>(args)...);
        return newNativeInstanceFrom(std::move(inst));
    } else if constexpr (std::is_void_v<Holder> && isInlineOptimizable_v<T>) {
        // SOO: small value types are constructed in place inside ValueNativeInstance, without the
        // customization factory.
        T*   unused  = nullptr;
        auto resolve = traits::detail::resolveCastSource<T>(unused);
        return std::make_unique<ValueNativeInstance<T>>(resolve.meta, std::forward<Args>(args)...);
    } else {
        auto inst = std::make_unique<T>(std::forward<Args>(args)...);
        return newNativeInstanceFrom(std::move(inst));
    }
}


} // namespace factory

} // namespace jspp::binding