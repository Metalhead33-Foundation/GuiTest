#ifndef LTELABELEDIT_HPP
#define LTELABELEDIT_HPP
/**
 * @file LteLabelEdit.hpp
 * @brief Shared edit-buffer state for in-place label editing in list-like controls.
 *
 * The view owns the row selection and the commit policy; this struct owns the text and the caret:
 * `begin` starts an edit on a row, `key` turns a key event into `Changed`, `Commit`, `Cancel` or
 * `Ignored`, and the caret moves by UTF-8 code point (Left/Right/Home/End, Backspace/Delete).
 */
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <cstddef>
#include <cstdint>
#include <string>

namespace Lotte {
namespace Gui {

/** @brief Edit buffer, caret and row it belongs to. */
struct LabelEditState {
	/** @brief What one key did to the edit. */
	enum class Result : std::uint8_t { Ignored, Changed, Commit, Cancel };
	bool editing = false;    ///< True while an edit is open.
	int row = -1;            ///< Row the edit belongs to.
	std::string buffer;      ///< Text being edited.
	std::size_t caret = 0;   ///< Caret byte offset in `buffer`.

	/// @brief True when the edit is open on @p index.
	[[nodiscard]] bool activeFor(int index) const noexcept { return editing && row == index; }
	/// @brief Opens an edit on @p index with @p text and the caret at its end.
	bool begin(int index, std::string text)
	{
		if (index < 0)
			return false;
		editing = true;
		row = index;
		buffer = std::move(text);
		caret = buffer.size();
		return true;
	}
	/// @brief Closes the edit without a value.
	void cancel() noexcept
	{
		editing = false;
		row = -1;
		buffer.clear();
		caret = 0;
	}
	/// @brief Moves the caret one UTF-8 code point left.
	void moveLeft() noexcept
	{
		if (caret == 0)
			return;
		--caret;
		while (caret > 0 && (static_cast<unsigned char>(buffer[caret]) & 0xC0u) == 0x80u)
			--caret;
	}
	/// @brief Moves the caret one UTF-8 code point right.
	void moveRight() noexcept
	{
		if (caret >= buffer.size())
			return;
		++caret;
		while (caret < buffer.size() && (static_cast<unsigned char>(buffer[caret]) & 0xC0u) == 0x80u)
			++caret;
	}
	/// @brief Removes the code point before the caret.
	void eraseBefore() noexcept
	{
		if (caret == 0)
			return;
		const std::size_t end = caret;
		moveLeft();
		buffer.erase(caret, end - caret);
	}
	/// @brief Removes the code point at the caret.
	void eraseAfter() noexcept
	{
		if (caret >= buffer.size())
			return;
		std::size_t end = caret + 1;
		while (end < buffer.size() && (static_cast<unsigned char>(buffer[end]) & 0xC0u) == 0x80u)
			++end;
		buffer.erase(caret, end - caret);
	}
	/// @brief Inserts one code point at the caret and advances it.
	void insert(char32_t character)
	{
		if (character < 0x80) {
			buffer.insert(caret, 1, static_cast<char>(character));
			++caret;
			return;
		}
		const std::string encoded = Lotte::Text::encodeUtf8(std::u32string(1, character));
		buffer.insert(caret, encoded);
		caret += encoded.size();
	}
	/// @brief Removes the last code point (kept for callers that mean "backspace").
	void eraseLast() noexcept
	{
		const std::size_t saved = caret;
		caret = buffer.size();
		eraseBefore();
		caret = saved < buffer.size() ? saved : buffer.size();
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
			eraseBefore();
			return Result::Changed;
		}
		if (event.code == KeyCode::Delete) {
			eraseAfter();
			return Result::Changed;
		}
		if (event.code == KeyCode::Left) {
			moveLeft();
			return Result::Changed;
		}
		if (event.code == KeyCode::Right) {
			moveRight();
			return Result::Changed;
		}
		if (event.code == KeyCode::Home) {
			caret = 0;
			return Result::Changed;
		}
		if (event.code == KeyCode::End) {
			caret = buffer.size();
			return Result::Changed;
		}
		if (event.character >= 32 && !hasModifier(event.modifiers, KeyModifier::Control)
			&& !hasModifier(event.modifiers, KeyModifier::Alt)) {
			insert(event.character);
			return Result::Changed;
		}
		return Result::Ignored;
	}
};

} // namespace Gui
} // namespace Lotte
#endif // LTELABELEDIT_HPP
