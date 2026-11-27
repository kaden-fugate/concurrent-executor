#include "executor/detail/chase_lev_deque.hpp"

#include <stdexcept>

namespace executor::detail {

ChaseLevDeque::ChaseLevDeque(size_t capacity) : _top{0}, _bottom{0} {
    if (capacity == 0)
        throw std::invalid_argument("ChaseLevDeque capacity must be greater than zero.");
    else if (capacity & (capacity - 1))
        throw std::invalid_argument("ChaseLevDeque needs 2^n capacity.");

    _capacity = capacity;
    _mask     = capacity - 1;

    _top    = capacity;
    _bottom = capacity;
    
    _buffer = std::make_unique<TaskHandle[]>(capacity);
}

// owner only!!
bool ChaseLevDeque::push_bottom(Task &task) {
    size_t bottom = _bottom.load(std::memory_order_relaxed);
    size_t top    = _top.load(std::memory_order_acquire);

    if (bottom - top >= _capacity) return false;

    size_t slot       = bottom & _mask;
    TaskHandle handle = std::make_shared<Task>(std::move(task));
    std::atomic_store_explicit(
        &_buffer[slot],
        std::move(handle), 
        std::memory_order_release
    );

    _bottom.store(bottom + 1, std::memory_order_release);
    return true;
}

// owner only!!
std::optional<Task> ChaseLevDeque::pop_bottom() {
    size_t bottom = _bottom.load(std::memory_order_relaxed) - 1;
    _bottom.store(bottom, std::memory_order_relaxed);

    // enforce all atomic load/stores before this fence stay before. load/store after
    // this fence stay after.
    std::atomic_thread_fence(std::memory_order_seq_cst);

    size_t top  = _top.load(std::memory_order_acquire);

    // deque was empty
    if (top > bottom) {
        _bottom.store(bottom + 1, std::memory_order_relaxed);
        return std::nullopt;
    }
    
    size_t     slot   = bottom & _mask;
    TaskHandle handle = std::atomic_load_explicit(
        &_buffer[slot],
        std::memory_order_acquire
    );

    if (top < bottom) return std::move(*handle);
    
    // this means top = bottom, may be in contention with a thief right now. need to
    // do a CAS to get it all sorted out
    bool success = _top.compare_exchange_strong(top, top + 1, 
        std::memory_order_seq_cst, std::memory_order_relaxed);
        
    _bottom.store(bottom + 1, std::memory_order_relaxed);

    if (success) return std::move(*handle);
    return std::nullopt;
}

// thief only!!
std::optional<Task> ChaseLevDeque::steal_top() {
    size_t top = _top.load(std::memory_order_acquire);

    std::atomic_thread_fence(std::memory_order_seq_cst);

    size_t bottom = _bottom.load(std::memory_order_acquire);

    if (top >= bottom) return std::nullopt;

    size_t     slot   = top & _mask;
    TaskHandle handle = std::atomic_load_explicit(
        &_buffer[slot],
        std::memory_order_acquire
    );

    bool success = _top.compare_exchange_strong(top, top + 1,
        std::memory_order_seq_cst, std::memory_order_relaxed);

    if (success) return std::move(*handle);
    return std::nullopt;
}

size_t ChaseLevDeque::capacity() const noexcept {
    return _capacity;
}

} // namespace