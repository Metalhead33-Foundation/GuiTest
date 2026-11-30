#ifndef ELVFIXEDSTACK_HPP
#define ELVFIXEDSTACK_HPP
/**
 * @file ElvFixedStack.hpp
 * @brief The fixed-capacity frame stack from `MhLib/Util/MhFixedStack`, with `push` returning the frame.
 *
 * Salvaged from `MhLib/Util/MhFixedStack.hpp` on the `GuiTest-legacy2` tree. It exists for
 * one job a `std::vector` is bad at: a recursive traversal (a scene graph, a skinning
 * chain, a matrix stack in a shader-style evaluator) pushes one frame per level and every
 * level needs a *reference* to its own frame. A `std::vector` reallocates, so the
 * references it handed out dangle; this stack never reallocates, so they do not.
 *
 * The one addition to the legacy surface is the reason to use it:
 *
 * @code
 * FixedStack<glm::mat4, 64> matrices;
 * glm::mat4& world = matrices.push();      // ready to write, no copy needed
 * world = parent * local;
 * // ... recurse with `world` ...
 * matrices.pop();
 * @endcode
 *
 * `push()` returns a reference to the new top, so a caller never builds a matrix twice or
 * passes one by value. `pushScope` wraps the push/pop pair in an RAII guard for
 * traversals that can return early.
 *
 * @note `T` must be default-constructible, because the storage is a `std::array<T, Capacity>`
 *       and `push()` value-initialises its frame (`T{}`) rather than exposing an
 *       indeterminate one. Use `emplace` to build a frame in place from arguments.
 * @note The stack is not thread-safe. A frame stack belongs to one traversal on one
 *       thread by construction; a second thread needs a second stack, which is why there
 *       is no lock.
 * @warning A reference returned by `push` is invalidated by `clear` and by the
 *          `FixedStack` destructor, and logically by `pop`: the next `push` writes
 *          over that frame. Do not keep a frame reference across a pop.
 */
#include <array>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
namespace Elv {
namespace Util {

/**
 * @brief A fixed-capacity LIFO frame stack whose `push` returns the frame.
 * @tparam T Frame type; must be default-constructible and copy/move assignable.
 * @tparam Capacity Maximum number of frames; must be non-zero.
 */
template <typename T, std::size_t Capacity> class FixedStack
{
	static_assert(Capacity > 0, "FixedStack: the capacity must be non-zero");
	static_assert(std::is_default_constructible_v<T>,
				  "FixedStack: a frame must be default-constructible, because push() value-initialises it");

public:
	/// @brief Frame type stored by the stack.
	using value_type = T;
	/// @brief Maximum number of live frames.
	static constexpr std::size_t capacity = Capacity;

	/**
	 * @brief RAII guard that pops the frame it pushed.
	 *
	 * `auto scope = stack.pushScope();` makes a traversal exception-safe and
	 * early-return-safe: every exit path pops exactly once. The guard is move-only,
	 * because two guards that both pop would corrupt the stack.
	 */
	class Scope
	{
	public:
		/**
		 * @brief Pushes a value-initialised frame and owns its lifetime.
		 * @param stack Stack to push onto.
		 */
		explicit Scope(FixedStack& stack) : stack_(&stack), frame_(&stack.push()) {}

		/**
		 * @brief Pushes a copy of @p value and owns its lifetime.
		 * @param stack Stack to push onto.
		 * @param value Frame to copy.
		 */
		Scope(FixedStack& stack, const T& value) : stack_(&stack), frame_(&stack.push(value)) {}

		/**
		 * @brief Pushes a moved frame and owns its lifetime.
		 * @param stack Stack to push onto.
		 * @param value Frame to move.
		 */
		Scope(FixedStack& stack, T&& value) : stack_(&stack), frame_(&stack.push(std::move(value))) {}

		/// @brief Pops the frame.
		~Scope()
		{
			if (stack_ != nullptr) stack_->pop();
		}

		/// @brief A guard owns one frame; copying it would pop twice.
		Scope(const Scope&) = delete;
		/// @brief A guard owns one frame; copying it would pop twice.
		Scope& operator=(const Scope&) = delete;

		/**
		 * @brief Moves the responsibility for the pop to another guard.
		 * @param other Guard to take the frame from.
		 */
		Scope(Scope&& other) noexcept : stack_(other.stack_), frame_(other.frame_)
		{
			other.stack_ = nullptr;
		}

		/**
		 * @brief Moves the responsibility for the pop to this guard.
		 * @param other Guard to take the frame from.
		 * @return A reference to this guard.
		 */
		Scope& operator=(Scope&& other) noexcept
		{
			if (this != &other) {
				if (stack_ != nullptr) stack_->pop();
				stack_ = other.stack_;
				frame_ = other.frame_;
				other.stack_ = nullptr;
			}
			return *this;
		}

		/**
		 * @brief Returns the frame the guard pushed.
		 * @return A reference to the live frame.
		 */
		[[nodiscard]] T& frame() const noexcept { return *frame_; }

		/**
		 * @brief Returns the frame the guard pushed.
		 * @return A reference to the live frame.
		 */
		[[nodiscard]] T& operator*() const noexcept { return *frame_; }

		/**
		 * @brief Returns the frame the guard pushed.
		 * @return A pointer to the live frame.
		 */
		[[nodiscard]] T* operator->() const noexcept { return frame_; }

	private:
		FixedStack* stack_ = nullptr; ///< Stack to pop from; null once moved-from.
		T* frame_ = nullptr;          ///< The frame this guard owns.
	};

	/// @brief Constructs an empty stack.
	FixedStack() = default;

	/// @brief Copy construction copies the live frames.
	FixedStack(const FixedStack&) = default;
	/**
	 * @brief Copy assignment copies the live frames.
	 * @return A reference to this stack.
	 */
	FixedStack& operator=(const FixedStack&) = default;
	/// @brief Move construction moves the live frames.
	FixedStack(FixedStack&&) noexcept = default;
	/**
	 * @brief Move assignment moves the live frames.
	 * @return A reference to this stack.
	 */
	FixedStack& operator=(FixedStack&&) noexcept = default;

	/**
	 * @brief Reports whether the stack holds no frames.
	 * @return True when @ref size is zero.
	 */
	[[nodiscard]] bool empty() const noexcept { return size_ == 0; }

	/**
	 * @brief Reports whether the stack cannot accept another frame.
	 * @return True when @ref size equals @ref capacity.
	 */
	[[nodiscard]] bool full() const noexcept { return size_ == Capacity; }

	/**
	 * @brief Number of live frames.
	 * @return The frame count.
	 */
	[[nodiscard]] std::size_t size() const noexcept { return size_; }

	/**
	 * @brief Pushes a value-initialised frame and returns it.
	 * @return A reference to the new top frame.
	 * @throws std::length_error When the stack is already full.
	 */
	T& push()
	{
		T& frame = acquire();
		frame = T {};
		return frame;
	}

	/**
	 * @brief Pushes a copy of @p value and returns the new frame.
	 * @param value Frame to copy.
	 * @return A reference to the new top frame.
	 * @throws std::length_error When the stack is already full.
	 */
	T& push(const T& value)
	{
		T& frame = acquire();
		frame = value;
		return frame;
	}

	/**
	 * @brief Pushes a moved frame and returns it.
	 * @param value Frame to move.
	 * @return A reference to the new top frame.
	 * @throws std::length_error When the stack is already full.
	 */
	T& push(T&& value)
	{
		T& frame = acquire();
		frame = std::move(value);
		return frame;
	}

	/**
	 * @brief Builds a frame in place from constructor arguments.
	 * @tparam Args Argument types of the frame constructor.
	 * @param args Arguments forwarded to `T`'s constructor.
	 * @return A reference to the new top frame.
	 * @throws std::length_error When the stack is already full.
	 */
	template <typename... Args> T& emplace(Args&&... args)
	{
		T& frame = acquire();
		frame = T(std::forward<Args>(args)...);
		return frame;
	}

	/**
	 * @brief Pushes a frame and returns a guard that pops it.
	 * @return An RAII guard owning the new frame.
	 * @throws std::length_error When the stack is already full.
	 */
	[[nodiscard]] Scope pushScope() { return Scope(*this); }

	/**
	 * @brief Pushes a copy of @p value and returns a guard that pops it.
	 * @param value Frame to copy.
	 * @return An RAII guard owning the new frame.
	 * @throws std::length_error When the stack is already full.
	 */
	[[nodiscard]] Scope pushScope(const T& value) { return Scope(*this, value); }

	/**
	 * @brief Removes the top frame.
	 * @note Popping an empty stack is a no-op rather than an error: an RAII unwinding path
	 *       has no useful way to react to it, and a balanced traversal never does it.
	 */
	void pop() noexcept
	{
		if (size_ != 0) --size_;
	}

	/**
	 * @brief Top frame.
	 * @return A reference to the most recently pushed frame.
	 * @throws std::out_of_range When the stack is empty.
	 */
	T& top()
	{
		requireFrames();
		return storage_[size_ - 1];
	}

	/**
	 * @brief Top frame.
	 * @return A reference to the most recently pushed frame.
	 * @throws std::out_of_range When the stack is empty.
	 */
	const T& top() const
	{
		requireFrames();
		return storage_[size_ - 1];
	}

	/**
	 * @brief Accesses a live frame by depth.
	 * @param index Zero-based depth, oldest frame first.
	 * @return A reference to the frame.
	 * @throws std::out_of_range When @p index is not live.
	 */
	T& operator[](std::size_t index)
	{
		requireFrame(index);
		return storage_[index];
	}

	/**
	 * @brief Accesses a live frame by depth.
	 * @param index Zero-based depth, oldest frame first.
	 * @return A reference to the frame.
	 * @throws std::out_of_range When @p index is not live.
	 */
	const T& operator[](std::size_t index) const
	{
		requireFrame(index);
		return storage_[index];
	}

	/**
	 * @brief Drops every frame.
	 * @note The objects stay constructed (they are elements of a `std::array`); only the
	 *       live count, and therefore the reachable range, changes.
	 */
	void clear() noexcept { size_ = 0; }

	/**
	 * @brief Mutable view of the live frames, oldest first.
	 * @return A span over `[0, size())`.
	 */
	[[nodiscard]] std::span<T> frames() noexcept { return std::span<T>(storage_.data(), size_); }

	/**
	 * @brief Read-only view of the live frames, oldest first.
	 * @return A span over `[0, size())`.
	 */
	[[nodiscard]] std::span<const T> frames() const noexcept
	{
		return std::span<const T>(storage_.data(), size_);
	}

	/**
	 * @brief Iterator to the oldest live frame.
	 * @return A pointer into the storage.
	 */
	[[nodiscard]] T* begin() noexcept { return storage_.data(); }
	/**
	 * @brief Iterator past the newest live frame.
	 * @return A pointer into the storage.
	 */
	[[nodiscard]] T* end() noexcept { return storage_.data() + size_; }
	/**
	 * @brief Iterator to the oldest live frame.
	 * @return A pointer into the storage.
	 */
	[[nodiscard]] const T* begin() const noexcept { return storage_.data(); }
	/**
	 * @brief Iterator past the newest live frame.
	 * @return A pointer into the storage.
	 */
	[[nodiscard]] const T* end() const noexcept { return storage_.data() + size_; }

private:
	/**
	 * @brief Claims the next slot.
	 * @return A reference to the slot, now counted as live.
	 * @throws std::length_error When the stack is already full.
	 */
	T& acquire()
	{
		if (size_ >= Capacity) {
			throw std::length_error("FixedStack: push on a full stack");
		}
		return storage_[size_++];
	}

	/// @brief Throws when no frame is live.
	void requireFrames() const
	{
		if (size_ == 0) throw std::out_of_range("FixedStack: the stack is empty");
	}

	/**
	 * @brief Throws when @p index does not name a live frame.
	 * @param index Frame depth to validate.
	 */
	void requireFrame(std::size_t index) const
	{
		if (index >= size_) throw std::out_of_range("FixedStack: frame index out of range");
	}

	std::array<T, Capacity> storage_ {}; ///< Pre-constructed frames; only `[0, size_)` is live.
	std::size_t size_ = 0;               ///< Number of live frames.
};

} // namespace Util
} // namespace Elv

#endif // ELVFIXEDSTACK_HPP
