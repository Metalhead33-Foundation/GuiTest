#ifndef LTELABELEDIT_HPP
#define LTELABELEDIT_HPP
/**
 * @file LteLabelEdit.hpp
 * @brief Shared edit-buffer state for in-place label editing in list-like controls.
 *
 * The view owns the row selection and the commit policy; this struct owns the text being typed:
 * `begin` starts an edit on a row, `key` turns a key event into `Changed`, `Commit`, `Cancel` or
 * `Ignored`, and `eraseLast` removes one UTF-8 code point.
 */
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <cstdint>
#include <string>

namespace Lotte {
namespace Gui {

/** @brief Edit buffer plus the row it belongs to. */
struct LabelEditState {
	/** @brief What one key did to the edit. */
	enum class Result : std::uint8_t { Ignored, Changed, Commit, Cancel };
	bool editing = false; ///< True while an edit is open.
	int row = -1;         ///< Row the edit belongs to.
	std::string buffer;   ///< Text being edited.

	/// @brief True when the edit is open on @p index.
	[[nodiscard]] bool activeFor(int index) const noexcept { return editing && row == index; }
	/// @brief Opens an edit on @p index with @p text; false for a negative row.
	bool begin(int index, std::string text)
	{
		if (index < 0)
			return false;
		editing = true;
		row = index;
		buffer = std::move(text);
		return true;
	}
	/// @brief Closes the edit without a value.
	void cancel() noexcept
	{
		editing = false;
		row = -1;
		buffer.clear();
	}
	/** @brief Removes the last UTF-8 code point. */
	void eraseLast() noexcept
	{
		while (!buffer.empty()) {
			const unsigned char back = static_cast<unsigned char>(buffer.back());
			buffer.pop_back();
			if ((back & 0xC0u) != 0x80u)
				break;
		}
	}
	/**
	 * @brief Applies one key while editing.
	 * @return `Commit` on Enter, `Cancel` on Escape, `Changed` on an edit, `Ignored` otherwise.
	 */
	Result key(const KeyEvent& event)
	{
		if (!event.pressed || !editing)
			return Result::Ignored;
		if (event.code == KeyCode::Enter)
			return Result::Commit;
		if (event.code == KeyCode::Escape)
			return Result::Cancel;
		if (event.code == KeyCode::Backspace) {
			eraseLast();
			return Result::Changed;
		}
		if (event.character >= 32 && !hasModifier(event.modifiers, KeyModifier::Control)
			&& !hasModifier(event.modifiers, KeyModifier::Alt)) {
			if (event.character < 0x80)
				buffer.push_back(static_cast<char>(event.character));
			else
				buffer += Lotte::Text::encodeUtf8(std::u32string(1, event.character));
			return Result::Changed;
		}
		return Result::Ignored;
	}
};

} // namespace Gui
} // namespace Lotte
#endif // LTELABELEDIT_HPP
