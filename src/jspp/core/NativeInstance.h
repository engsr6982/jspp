#pragma once
#include <memory>
#include <typeindex>

#include "Exception.h"

namespace jspp {

struct ClassMeta;
class enable_trampoline;

/// Connects a trampoline instance with the fixture that holds the object. Either side can be
/// destroyed first.
struct TrampolineLink {
    enable_trampoline* tramp  = nullptr;
    NativeInstance*    holder = nullptr;
};

class NativeInstance {
protected:
    friend class Engine;

    ClassMeta const* meta_;

    /// Binding to the trampoline of the object this fixture holds. Null until a wrapper binds it.
    std::shared_ptr<TrampolineLink> trampolineLink_{nullptr};

    inline std::shared_ptr<TrampolineLink>& trampolineLink() noexcept { return trampolineLink_; }

    /**
     * @brief Called from the destructor of a fixture that holds a trampoline instance.
     *
     * The fixture is going away, so the instance forgets the script wrapper. Virtual calls through
     * the instance then fall back to the C++ implementations (or raise, for pure virtual methods).
     */
    void unlinkTrampoline() noexcept;

public:
    explicit NativeInstance(ClassMeta const* meta) : meta_(meta) {}
    virtual ~NativeInstance() = default;

    JSPP_DISABLE_COPY(NativeInstance);

    [[nodiscard]] inline ClassMeta const* meta() const { return meta_; }

    virtual bool is_expired() const = 0;

    virtual void invalidate() = 0;

    virtual std::type_index type_id() const = 0;

    virtual bool is_const() const = 0;

    virtual void* cast(std::type_index target_type) const = 0;

    virtual std::shared_ptr<void> get_shared_ptr() const { return nullptr; }

    /**
     * @brief Returns a reference to the owned object that also keeps the script wrapper alive.
     *
     * nullptr when no wrapper is bound, in which case the caller falls back to get_shared_ptr.
     */
    virtual std::shared_ptr<void> acquire_keep_alive() { return nullptr; }

    virtual std::unique_ptr<NativeInstance> clone() const = 0;

    virtual bool is_owned() const = 0;

    virtual void* release_ownership() = 0;

    virtual enable_trampoline* get_trampoline() const { return nullptr; }

    /**
     * Let this instance expire together with a parent instance.
     *
     * Used by kReferenceInternal member wrappers, which only hold a raw pointer into the
     * parent object's memory: after the parent is invalidated, reading the member must
     * throw instead of reading freed memory.
     *
     * @param parent Not owned. The child's JS wrapper keeps the parent wrapper alive, so
     *        the parent instance cannot be destroyed before the child instance.
     * @note The default implementation ignores the parent.
     */
    virtual void linkParent(NativeInstance const* parent) noexcept { (void)parent; }

    /// Throws ReferenceError with the instance type in the message.
    [[noreturn]]
    void throwExpired() const {
        throw Exception{
            std::string{"Accessing destroyed instance of type "} + type_id().name(),
            Exception::Type::ReferenceError
        };
    }

    /// Throws ReferenceError when the fixture no longer refers to a live object.
    void throwIfExpired() const {
        if (is_expired()) {
            throwExpired();
        }
    }

    template <typename T>
    T* unwrap() const {
        if (is_expired()) {
            throwExpired();
        }
        if (is_const() && !std::is_const_v<T>) {
            throw Exception("Cannot unwrap const instance to mutable pointer");
        }
        void* raw = cast(std::type_index(typeid(std::remove_cv_t<T>)));
        if (!raw) {
            throw Exception{
                std::string{"Cannot cast instance of type "} + type_id().name() + " to " + typeid(T).name(),
                Exception::Type::TypeError
            };
        }
        return static_cast<T*>(raw);
    }
};


} // namespace jspp