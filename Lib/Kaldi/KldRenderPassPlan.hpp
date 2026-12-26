#ifndef KLDRENDERPASSPLAN_HPP
#define KLDRENDERPASSPLAN_HPP
/**
 * @file KldRenderPassPlan.hpp
 * @brief The subpass list of the open render pass, for the backends that emulate subpasses.
 *
 * Vulkan translates `Kld::RenderPassDescriptor::subpasses` into its own render pass object. OpenGL
 * and Direct3D 11/12 have no subpasses, so they emulate one by switching the bound colour
 * attachments at `Kld::OpNextSubpass` - which needs the descriptor's subpass list to outlive the
 * call that began the pass. This class is the copy those backends share: it takes the list at
 * `BeginRenderPass`, hands out the active subpass's attachment indices, and advances on
 * `NextSubpass` under one bounds rule everywhere.
 *
 * @section kldrenderpassplan_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the subpass vocabulary | `Kld::RenderPassSubpass`, `Kld::RenderPassDescriptor` (`KaldiOperation.hpp`) | a second subpass description |
 *
 * This is a copy of the descriptor's own words, not a second description: no field exists here
 * that the descriptor does not have. A descriptor with `subpasses == nullptr` (the implicit single
 * subpass) is the fast path and allocates nothing.
 */
#include <Kaldi/KaldiOperation.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Kld {

/**
 * @brief The active subpass of an open render pass, copied from its descriptor.
 *
 * `begin` is called by `BeginRenderPass`, `next` by `NextSubpass` and `reset` by `EndRenderPass`.
 * While `hasSubpasses` is false the pass is the classic single subpass: every colour attachment in
 * use, the depth attachment used, and a `NextSubpass` is an error because there is nothing to
 * advance to.
 */
class RenderPassPlan {
public:
	/** @brief Takes the subpass list of @p descriptor; a null list means the implicit subpass. */
	void begin(const RenderPassDescriptor& descriptor)
	{
		reset();
		if (descriptor.subpasses == nullptr || descriptor.subpassCount == 0u) {
			return;
		}
		subpasses_.resize(descriptor.subpassCount);
		for (std::uint32_t index = 0; index < descriptor.subpassCount; ++index) {
			const RenderPassSubpass& source = descriptor.subpasses[index];
			Subpass& target = subpasses_[index];
			target.usesDepthStencil = source.usesDepthStencil;
			if (source.colorAttachmentIndices != nullptr && source.colorAttachmentCount > 0u) {
				target.colorAttachmentIndices.assign(source.colorAttachmentIndices,
						source.colorAttachmentIndices + source.colorAttachmentCount);
			}
			if (source.inputAttachmentIndices != nullptr && source.inputAttachmentCount > 0u) {
				target.inputAttachmentIndices.assign(source.inputAttachmentIndices,
						source.inputAttachmentIndices + source.inputAttachmentCount);
			}
		}
	}

	/** @brief Forgets the pass; called when it ends. */
	void reset() noexcept
	{
		subpasses_.clear();
		active_ = 0;
	}

	/** @brief True when the pass named explicit subpasses (otherwise the implicit single one). */
	[[nodiscard]] bool hasSubpasses() const noexcept { return !subpasses_.empty(); }

	/** @brief Index of the active subpass; zero for the implicit single subpass. */
	[[nodiscard]] std::uint32_t activeSubpass() const noexcept { return active_; }

	/** @brief Colour attachment indices of the active subpass (empty for the implicit subpass). */
	[[nodiscard]] std::span<const std::uint32_t> colorAttachmentIndices() const noexcept
	{
		if (subpasses_.empty()) {
			return {};
		}
		return subpasses_[active_].colorAttachmentIndices;
	}

	/** @brief Tile-local input attachment indices of the active subpass. */
	[[nodiscard]] std::span<const std::uint32_t> inputAttachmentIndices() const noexcept
	{
		if (subpasses_.empty()) {
			return {};
		}
		return subpasses_[active_].inputAttachmentIndices;
	}

	/** @brief Whether the active subpass uses the depth attachment; true for the implicit subpass. */
	[[nodiscard]] bool usesDepthStencil() const noexcept
	{
		return subpasses_.empty() || subpasses_[active_].usesDepthStencil;
	}

	/**
	 * @brief Advances to the next subpass.
	 * @return False when there is no next subpass; the caller reports the invalid command.
	 */
	bool next() noexcept
	{
		if (subpasses_.empty() || active_ + 1u >= subpasses_.size()) {
			return false;
		}
		++active_;
		return true;
	}

private:
	struct Subpass {
		std::vector<std::uint32_t> colorAttachmentIndices;
		std::vector<std::uint32_t> inputAttachmentIndices;
		bool usesDepthStencil = true;
	};
	std::vector<Subpass> subpasses_;
	std::uint32_t active_ = 0;
};

} // namespace Kld

#endif // KLDRENDERPASSPLAN_HPP
