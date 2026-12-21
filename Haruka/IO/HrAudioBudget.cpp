#include "HrAudioBudget.hpp"
#include <limits>
#include <memory_resource>
#include <mutex>
#include <new>
#include <string>

namespace Hrk {

namespace {

struct AudioAllocationTag {
	std::string label;
};

} // namespace

struct AudioBudgetState {
	Euph::Asset::ResourceRegistry* registry = nullptr;
	Euph::Asset::ResidencyManager* residency = nullptr;
	std::pmr::memory_resource* backing = nullptr;
	mutable std::mutex mutex;
	Euph::Asset::AssetId nextAssetId = 1;
	std::uint64_t pmrBytes = 0;
	Euph::Asset::AssetId pmrPoolId = 0;
};

namespace {

bool budgetFits(const AudioBudgetState& state, Euph::Asset::BudgetKind kind,
		std::uint64_t additionalBytes) noexcept
{
	const std::uint64_t budget = state.residency->budget(kind);
	const std::uint64_t used = state.residency->currentUsage(kind);
	if (used > budget) {
		return false;
	}
	return additionalBytes <= budget - used;
}

bool fitsReservation(const AudioBudgetState& state, std::uint64_t additionalBytes) noexcept
{
	return budgetFits(state, Euph::Asset::BudgetKind::CpuBytes, additionalBytes)
		&& budgetFits(state, Euph::Asset::BudgetKind::AudioBytes, additionalBytes);
}

Euph::Asset::AssetId createEntryLocked(AudioBudgetState& state, std::string_view label,
		std::uint64_t bytes, Euph::Asset::StreamPriority priority)
{
	Euph::Asset::AssetId id = state.nextAssetId++;
	while (state.registry->isAlive(id)) {
		id = state.nextAssetId++;
	}
	state.registry->create(Euph::Asset::ResourceKind::Audio, id);
	state.registry->setState(id, Euph::Asset::ResidencyState::Requested);
	state.registry->setState(id, Euph::Asset::ResidencyState::LoadingIO);
	state.registry->setState(id, Euph::Asset::ResidencyState::Decoding);
	state.registry->setState(id, Euph::Asset::ResidencyState::Resident);
	Euph::Asset::ResidentPayload payload;
	payload.data = std::make_shared<AudioAllocationTag>(AudioAllocationTag { std::string(label) });
	payload.bytes = bytes;
	payload.type = label.empty() ? std::string("audio") : std::string(label);
	state.registry->setPayload(id, std::move(payload));
	state.registry->setCost(id, Euph::Asset::BudgetKind::CpuBytes, bytes);
	state.registry->setCost(id, Euph::Asset::BudgetKind::AudioBytes, bytes);
	state.registry->setPriority(id, priority);
	return id;
}

} // namespace

AudioMemoryReservation::AudioMemoryReservation(std::shared_ptr<AudioBudgetState> state,
		Euph::Asset::AssetId assetId, std::uint64_t bytes) noexcept
	: state_(std::move(state))
	, assetId_(assetId)
	, bytes_(bytes)
{
}

AudioMemoryReservation::~AudioMemoryReservation()
{
	release();
}

AudioMemoryReservation::AudioMemoryReservation(AudioMemoryReservation&& other) noexcept
	: state_(std::move(other.state_))
	, assetId_(other.assetId_)
	, bytes_(other.bytes_)
{
	other.assetId_ = 0;
	other.bytes_ = 0;
}

AudioMemoryReservation& AudioMemoryReservation::operator=(AudioMemoryReservation&& other) noexcept
{
	if (this == &other) {
		return *this;
	}
	release();
	state_ = std::move(other.state_);
	assetId_ = other.assetId_;
	bytes_ = other.bytes_;
	other.assetId_ = 0;
	other.bytes_ = 0;
	return *this;
}

bool AudioMemoryReservation::update(std::uint64_t newBytes)
{
	if (!valid()) {
		return false;
	}
	if (newBytes == bytes_) {
		return true;
	}
	auto state = state_;
	std::lock_guard<std::mutex> lock(state->mutex);
	if (!state->registry->isAlive(assetId_)) {
		assetId_ = 0;
		bytes_ = 0;
		state_.reset();
		return false;
	}
	if (newBytes > bytes_) {
		const std::uint64_t extra = newBytes - bytes_;
		if (!fitsReservation(*state, extra)) {
			return false;
		}
	}
	state->registry->setCost(assetId_, Euph::Asset::BudgetKind::CpuBytes, newBytes);
	state->registry->setCost(assetId_, Euph::Asset::BudgetKind::AudioBytes, newBytes);
	bytes_ = newBytes;
	return true;
}

void AudioMemoryReservation::release() noexcept
{
	if (!state_ || assetId_ == 0) {
		state_.reset();
		assetId_ = 0;
		bytes_ = 0;
		return;
	}
	auto state = std::move(state_);
	std::lock_guard<std::mutex> lock(state->mutex);
	if (state->registry != nullptr) {
		state->registry->destroy(assetId_);
	}
	assetId_ = 0;
	bytes_ = 0;
}

AudioMemoryBudget::AudioMemoryBudget(Euph::Asset::ResourceRegistry& registry,
		Euph::Asset::ResidencyManager& residency, std::pmr::memory_resource* memRes)
	: state_(std::make_shared<AudioBudgetState>())
{
	state_->registry = &registry;
	state_->residency = &residency;
	state_->backing = memRes != nullptr ? memRes : std::pmr::get_default_resource();
}

AudioMemoryBudget::~AudioMemoryBudget() = default;
AudioMemoryBudget::AudioMemoryBudget(AudioMemoryBudget&&) noexcept = default;
AudioMemoryBudget& AudioMemoryBudget::operator=(AudioMemoryBudget&&) noexcept = default;

std::pmr::memory_resource* AudioMemoryBudget::backingResource() const noexcept
{
	return state_ != nullptr ? state_->backing : nullptr;
}

void* AudioMemoryBudget::do_allocate(std::size_t bytes, std::size_t alignment)
{
	if (!state_ || state_->backing == nullptr) {
		return std::pmr::get_default_resource()->allocate(bytes, alignment);
	}
	auto state = state_;
	std::lock_guard<std::mutex> lock(state->mutex);
	if (!fitsReservation(*state, bytes)) {
		throw std::bad_alloc();
	}
	void* pointer = state->backing->allocate(bytes, alignment);
	try {
		if (state->pmrPoolId == 0) {
			state->pmrPoolId = createEntryLocked(*state, "pmr-pool", 0,
				Euph::Asset::StreamPriority {});
		}
		state->pmrBytes += bytes;
		state->registry->setCost(state->pmrPoolId,
			Euph::Asset::BudgetKind::CpuBytes, state->pmrBytes);
		state->registry->setCost(state->pmrPoolId,
			Euph::Asset::BudgetKind::AudioBytes, state->pmrBytes);
	} catch (...) {
		state->backing->deallocate(pointer, bytes, alignment);
		throw;
	}
	return pointer;
}

void AudioMemoryBudget::do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment)
{
	if (pointer == nullptr) {
		return;
	}
	if (!state_ || state_->backing == nullptr) {
		std::pmr::get_default_resource()->deallocate(pointer, bytes, alignment);
		return;
	}
	auto state = state_;
	std::lock_guard<std::mutex> lock(state->mutex);
	state->backing->deallocate(pointer, bytes, alignment);
	if (state->pmrBytes >= bytes) {
		state->pmrBytes -= bytes;
	} else {
		state->pmrBytes = 0;
	}
	if (state->pmrPoolId != 0) {
		if (state->pmrBytes == 0) {
			state->registry->destroy(state->pmrPoolId);
			state->pmrPoolId = 0;
		} else {
			state->registry->setCost(state->pmrPoolId,
				Euph::Asset::BudgetKind::CpuBytes, state->pmrBytes);
			state->registry->setCost(state->pmrPoolId,
				Euph::Asset::BudgetKind::AudioBytes, state->pmrBytes);
		}
	}
}

bool AudioMemoryBudget::do_is_equal(const std::pmr::memory_resource& other) const noexcept
{
	return this == &other;
}

void AudioMemoryBudget::setBudget(Euph::Asset::BudgetKind kind, std::uint64_t bytes)
{
	std::lock_guard<std::mutex> lock(state_->mutex);
	state_->residency->setBudget(kind, bytes);
}

void AudioMemoryBudget::setBudgets(std::uint64_t cpuBytes, std::uint64_t audioBytes)
{
	std::lock_guard<std::mutex> lock(state_->mutex);
	state_->residency->setBudget(Euph::Asset::BudgetKind::CpuBytes, cpuBytes);
	state_->residency->setBudget(Euph::Asset::BudgetKind::AudioBytes, audioBytes);
}

std::uint64_t AudioMemoryBudget::budget(Euph::Asset::BudgetKind kind) const
{
	std::lock_guard<std::mutex> lock(state_->mutex);
	return state_->residency->budget(kind);
}

std::uint64_t AudioMemoryBudget::usage(Euph::Asset::BudgetKind kind) const
{
	std::lock_guard<std::mutex> lock(state_->mutex);
	return state_->residency->currentUsage(kind);
}

std::uint64_t AudioMemoryBudget::audioUsage() const
{
	return usage(Euph::Asset::BudgetKind::AudioBytes);
}

std::uint64_t AudioMemoryBudget::cpuUsage() const
{
	return usage(Euph::Asset::BudgetKind::CpuBytes);
}

bool AudioMemoryBudget::withinBudgets() const
{
	std::lock_guard<std::mutex> lock(state_->mutex);
	return state_->residency->withinBudgets();
}

std::shared_ptr<AudioMemoryReservation> AudioMemoryBudget::reserve(std::uint64_t bytes,
		std::string_view label, Euph::Asset::StreamPriority priority)
{
	if (bytes == 0 || !state_ || state_->registry == nullptr || state_->residency == nullptr) {
		return nullptr;
	}
	auto state = state_;
	std::lock_guard<std::mutex> lock(state->mutex);
	if (!fitsReservation(*state, bytes)) {
		// The resident set may already be over a lowered ceiling; let the shared manager
		// reclaim explicitly evictable entries before refusing this allocation.
		if (!state->residency->withinBudgets()) {
			state->residency->evictUntilWithinBudgetDetailed();
		}
		if (!fitsReservation(*state, bytes)) {
			return nullptr;
		}
	}
	const Euph::Asset::AssetId id = createEntryLocked(*state, label, bytes, priority);
	return std::shared_ptr<AudioMemoryReservation>(
		new AudioMemoryReservation(state, id, bytes));
}

} // namespace Hrk
