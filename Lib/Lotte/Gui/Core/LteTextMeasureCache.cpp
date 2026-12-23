#include <Lotte/Gui/Core/LteTextMeasureCache.hpp>
#include <utility>

namespace Lotte {
namespace Gui {

TextMeasureCache::TextMeasureCache(TextMeasurer measurer, std::size_t capacity)
	: source(std::move(measurer)), capacity_(capacity)
{
}

glm::fvec2 TextMeasureCache::measure(const std::string& text, const Text::TextAttributes& attributes)
{
	const Key key { text, attributes.familyName, attributes.size,
		static_cast<std::uint16_t>(attributes.effectiveWeight()), attributes.italic };
	if (capacity_ > 0) {
		const auto found = entries_.find(key);
		if (found != entries_.end()) {
			++hitCount_;
			return found->second;
		}
	}
	++missCount_;
	const glm::fvec2 measured = source ? source(text, attributes) : glm::fvec2(0.0f);
	if (capacity_ == 0) {
		return measured;
	}
	entries_.emplace(key, measured);
	order_.push_back(key);
	while (entries_.size() > capacity_ && !order_.empty()) {
		entries_.erase(order_.front());
		order_.pop_front();
	}
	return measured;
}

TextMeasurer TextMeasureCache::measurer()
{
	return [this](const std::string& text, const Text::TextAttributes& attributes) {
		return measure(text, attributes);
	};
}

void TextMeasureCache::clear() noexcept
{
	entries_.clear();
	order_.clear();
	hitCount_ = 0;
	missCount_ = 0;
}

void TextMeasureCache::setCapacity(std::size_t capacity)
{
	capacity_ = capacity;
	while (entries_.size() > capacity_ && !order_.empty()) {
		entries_.erase(order_.front());
		order_.pop_front();
	}
}

std::size_t TextMeasureCache::KeyHash::operator()(const Key& key) const noexcept
{
	std::size_t hash = std::hash<std::string>{}(key.text);
	const auto combine = [&hash](std::size_t value) noexcept {
		hash ^= value + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
	};
	combine(std::hash<std::string>{}(key.family));
	combine(std::hash<float>{}(key.size));
	combine(std::hash<std::uint16_t>{}(key.weight));
	combine(std::hash<bool>{}(key.italic));
	return hash;
}

} // namespace Gui
} // namespace Lotte
