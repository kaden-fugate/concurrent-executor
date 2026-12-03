#ifndef CHASE_LEV_DEQUE_HPP
#define CHASE_LEV_DEQUE_HPP

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>

namespace executor::detail {

using size_t     = std::size_t;
using Task       = std::function<void()>;
using TaskHandle = std::shared_ptr<Task>;

class ChaseLevDeque {
public:
    explicit ChaseLevDeque(size_t);
    ~ChaseLevDeque() = default;

    ChaseLevDeque(const ChaseLevDeque&) = delete;
    ChaseLevDeque(ChaseLevDeque&&)      = delete;

    ChaseLevDeque& operator=(const ChaseLevDeque&) = delete;
    ChaseLevDeque& operator=(ChaseLevDeque&&)      = delete;

    // owner only - false when deque is full
    bool push_bottom(Task&);

    // owner only
    [[nodiscard]] std::optional<Task> pop_bottom();

    // thief only
    [[nodiscard]] std::optional<Task> steal_top();
    [[nodiscard]] size_t capacity() const noexcept;

private:
    std::unique_ptr<TaskHandle[]> _buffer;

    size_t _capacity;
    size_t _mask;

    std::atomic<std::size_t> _top{0};
    std::atomic<std::size_t> _bottom{0};
};

} // namespace

#endif