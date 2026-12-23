#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief One effect bit and its stable name.
struct EffectName {
	DropEffect effect;
	const char* name;
};

/// @brief Every named effect, in the priority order @ref chooseDropEffect falls back to.
constexpr EffectName EffectNames[] = {
	{ DropEffect::Copy, "copy" },
	{ DropEffect::Move, "move" },
	{ DropEffect::Link, "link" },
};

/// @brief The highest-priority bit in @p mask, or zero for an empty mask.
DropEffects highestPriority(DropEffects mask) noexcept
{
	if (hasDropEffect(mask, DropEffect::Copy)) {
		return static_cast<DropEffects>(DropEffect::Copy);
	}
	if (hasDropEffect(mask, DropEffect::Move)) {
		return static_cast<DropEffects>(DropEffect::Move);
	}
	if (hasDropEffect(mask, DropEffect::Link)) {
		return static_cast<DropEffects>(DropEffect::Link);
	}
	return 0;
}

} // namespace

const char* dropEffectName(DropEffect effect) noexcept
{
	for (const EffectName& entry : EffectNames) {
		if (entry.effect == effect) {
			return entry.name;
		}
	}
	return "none";
}

bool parseDropEffect(std::string_view name, DropEffect& effect) noexcept
{
	for (const EffectName& entry : EffectNames) {
		if (name == entry.name) {
			effect = entry.effect;
			return true;
		}
	}
	effect = DropEffect::None;
	return false;
}

DropEffects chooseDropEffect(DropEffects allowed, DropEffects targetAllowed,
	DropEffects proposed) noexcept
{
	const auto available = static_cast<DropEffects>(allowed & targetAllowed);
	if (available == 0) {
		return 0;
	}
	const auto proposedAvailable = static_cast<DropEffects>(available & proposed);
	// A proposal that survives the intersection is what the user asked for (the modifier held); a
	// proposal that does not survives nowhere, so the fixed Copy > Move > Link order decides.
	return highestPriority(proposedAvailable != 0 ? proposedAvailable : available);
}

void DataObject::setText(std::string_view text)
{
	items.clear();
	addText(DataFormats::Text, text);
}

void DataObject::addText(std::string_view format, std::string_view text)
{
	std::vector<std::byte> bytes(text.size());
	for (std::size_t index = 0; index < text.size(); ++index) {
		bytes[index] = static_cast<std::byte>(static_cast<unsigned char>(text[index]));
	}
	addBytes(format, std::move(bytes));
}

void DataObject::addBytes(std::string_view format, std::vector<std::byte> bytes)
{
	for (Entry& entry : items) {
		if (entry.format == format) {
			// Replacing in place keeps the object's offered order stable, which is what a host
			// that lists "the formats it knows" expects after an update.
			entry.data = std::move(bytes);
			return;
		}
	}
	Entry entry;
	entry.format = std::string(format);
	entry.data = std::move(bytes);
	items.push_back(std::move(entry));
}

bool DataObject::hasFormat(std::string_view format) const noexcept
{
	for (const Entry& entry : items) {
		if (entry.format == format) {
			return true;
		}
	}
	return false;
}

std::vector<std::string> DataObject::formats() const
{
	std::vector<std::string> out;
	out.reserve(items.size());
	for (const Entry& entry : items) {
		out.push_back(entry.format);
	}
	return out;
}

const std::vector<std::byte>* DataObject::bytes(std::string_view format) const noexcept
{
	for (const Entry& entry : items) {
		if (entry.format == format) {
			return &entry.data;
		}
	}
	return nullptr;
}

bool DataObject::text(std::string_view format, std::string* out) const
{
	const std::vector<std::byte>* data = bytes(format);
	if (data == nullptr) {
		return false;
	}
	if (out == nullptr) {
		return true;
	}
	out->clear();
	if (!data->empty()) {
		out->assign(reinterpret_cast<const char*>(data->data()), data->size());
	}
	return true;
}

std::optional<std::string> DataObject::bestFormat(std::span<const std::string_view> accepted) const
{
	if (accepted.empty()) {
		if (items.empty()) {
			return std::nullopt;
		}
		return items.front().format;
	}
	for (const std::string_view format : accepted) {
		if (hasFormat(format)) {
			return std::string(format);
		}
	}
	return std::nullopt;
}

Clipboard clipboardFor(ClipboardBackend& backend)
{
	Clipboard clipboard;
	clipboard.read = [&backend]() { return backend.read(); };
	clipboard.write = [&backend](const DataObject& object) { backend.write(object); };
	return clipboard;
}

} // namespace Gui
} // namespace Lotte
