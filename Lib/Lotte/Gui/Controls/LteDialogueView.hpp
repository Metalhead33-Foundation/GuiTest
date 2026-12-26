#ifndef LTEDIALOGUEVIEW_HPP
#define LTEDIALOGUEVIEW_HPP
/**
 * @file LteDialogueView.hpp
 * @brief MML-rich scrolling @ref Lotte::Gui::LogView and interactive @ref Lotte::Gui::DialogueView.
 *
 * Covers Baldur's Gate combat/dialogue logs and TES III–V dialogue/journal transcripts with
 * channel filtering, pinned-to-bottom auto-scroll, speaker portrait header, typewriter reveal,
 * and numbered clickable/keyboard/gamepad replies.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Text/LteMml.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One entry stored in a @ref Lotte::Gui::LogView. */
struct LogEntry {
	std::uint64_t id = 0;
	std::string channel;
	std::string timestamp;
	std::string mmlText;
	glm::fvec4 colour { 0.92f, 0.92f, 0.88f, 1.0f };
};

/** @brief Visual and scroll settings for @ref Lotte::Gui::LogView. */
struct LogViewStyle {
	glm::fvec4 background { 0.08f, 0.09f, 0.12f, 0.92f };
	glm::fvec4 border { 0.40f, 0.42f, 0.48f, 0.90f };
	glm::fvec4 timestampColour { 0.62f, 0.65f, 0.72f, 1.0f };
	float padding = 8.0f;
	float lineHeight = 20.0f;
	float entryGap = 4.0f;
	float wheelStep = 36.0f;
};

/** @brief Scrolling MML transcript log with channel filtering and pinned-to-bottom auto-scroll. */
class MH_LOTTE_API LogView : public Widget {
public:
	LogView() { setFlag(true, WidgetStateFlag::Enabled); }

	void setMaxEntries(std::size_t maxEntries);
	std::size_t maxEntries() const noexcept { return maxEntries_; }
	void addEntry(LogEntry entry);
	void clearEntries() noexcept;
	const std::vector<LogEntry>& entries() const noexcept { return entries_; }
	std::vector<const LogEntry*> visibleEntries() const;

	void setChannelEnabled(std::string_view channel, bool enabled);
	bool isChannelEnabled(std::string_view channel) const noexcept;
	void clearChannelFilter() noexcept;
	void setShowTimestamps(bool show) noexcept { showTimestamps_ = show; }
	bool showTimestamps() const noexcept { return showTimestamps_; }

	bool isPinnedToBottom() const noexcept { return pinnedToBottom_; }
	void scrollToBottom() noexcept;
	void scrollBy(float deltaPixels) noexcept;
	float scrollOffset() const noexcept { return scrollOffset_; }
	float maxScrollOffset() const noexcept;

	const LogViewStyle& logViewStyle() const noexcept { return style_; }
	void setLogViewStyle(const LogViewStyle& value) noexcept { style_ = value; }
	void setActionResolver(Text::MmlParser::ActionResolver resolver) { actionResolver_ = std::move(resolver); }
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }
	void setTextMeasurer(TextMeasurer measurer) { measurer_ = std::move(measurer); }

	bool selectable() const noexcept override { return true; }
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override { return false; }
	bool onWheel(float notches, const glm::fvec2& offset) override;
	bool keyPress(const KeyEvent& event) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	std::size_t maxEntries_ = 500;
	std::vector<LogEntry> entries_;
	std::unordered_set<std::string> disabledChannels_;
	bool showTimestamps_ = true;
	bool pinnedToBottom_ = true;
	float scrollOffset_ = 0.0f;
	LogViewStyle style_;
	Text::MmlParser::ActionResolver actionResolver_;
	TextPainter textPainter_;
	TextMeasurer measurer_;
};

/** @brief One selectable player reply in a @ref Lotte::Gui::DialogueView. */
struct DialogueReply {
	std::string id;
	std::string text;
	bool enabled = true;
	bool visited = false;
};

/** @brief Visual and typewriter settings for @ref Lotte::Gui::DialogueView. */
struct DialogueViewStyle {
	glm::fvec4 background { 0.09f, 0.09f, 0.12f, 0.94f };
	glm::fvec4 border { 0.54f, 0.48f, 0.34f, 0.95f };
	glm::fvec4 speakerColour { 0.98f, 0.86f, 0.48f, 1.0f };
	glm::fvec4 bodyColour { 0.93f, 0.92f, 0.88f, 1.0f };
	glm::fvec4 replyColour { 0.88f, 0.88f, 0.92f, 1.0f };
	glm::fvec4 replyHoverColour { 0.24f, 0.28f, 0.38f, 0.85f };
	glm::fvec4 replySelectedColour { 0.32f, 0.36f, 0.48f, 0.95f };
	glm::fvec4 replyVisitedColour { 0.62f, 0.64f, 0.70f, 1.0f };
	glm::fvec4 replyDisabledColour { 0.44f, 0.44f, 0.46f, 0.85f };
	float portraitSize = 64.0f;
	float padding = 12.0f;
	float replyRowHeight = 26.0f;
	float replyGap = 4.0f;
	float defaultTypewriterCharsPerSec = 45.0f;
};

/** @brief Interactive RPG dialogue panel with portrait, MML typewriter reveal, and numbered replies. */
class MH_LOTTE_API DialogueView : public Widget {
public:
	DialogueView();

	void setSpeaker(std::string name, GuiTextureBinding portrait = {}, TextureCoordDuo portraitUv = {});
	const std::string& speakerName() const noexcept { return speakerName_; }

	void setBodyMml(std::string mmlText, bool startTypewriter = true);
	const std::string& bodyMml() const noexcept { return bodyMml_; }

	void setReplies(std::vector<DialogueReply> replies);
	const std::vector<DialogueReply>& replies() const noexcept { return replies_; }
	int selectedReplyIndex() const noexcept { return selectedReplyIndex_; }
	int hoveredReplyIndex() const noexcept { return hoveredReplyIndex_; }

	void setTypewriterSpeed(float charsPerSecond) noexcept;
	float typewriterSpeed() const noexcept { return typewriterSpeed_; }
	void advance(float deltaSeconds) { timedUpdate(deltaSeconds); }
	bool isRevealComplete() const noexcept;
	std::size_t revealedCodepoints() const noexcept { return revealedCodepoints_; }
	std::size_t totalCodepoints() const noexcept { return totalCodepoints_; }
	void skipTypewriter();
	std::string revealedPlainText() const;

	const DialogueViewStyle& dialogueViewStyle() const noexcept { return style_; }
	void setDialogueViewStyle(const DialogueViewStyle& value) noexcept { style_ = value; }
	void setActionResolver(Text::MmlParser::ActionResolver resolver);
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }
	void setTextMeasurer(TextMeasurer measurer) { measurer_ = std::move(measurer); }

	bool selectable() const noexcept override { return true; }
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	bool keyPress(const KeyEvent& event) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

	/** @brief Emitted when an enabled reply is chosen via click, Enter/Space, or digit key. */
	Elv::Util::Signal<std::size_t, const DialogueReply&> replySelected;
	/** @brief Emitted once when the typewriter reveal reaches the end of the body text. */
	Elv::Util::Signal<> typewriterCompleted;

protected:
	void timedUpdate(float deltaSeconds) override;

private:
	void reparseBody();
	int replyIndexAtPoint(const glm::fvec2& point) const noexcept;
	bool stepReplySelection(int delta);
	bool selectReply(std::size_t index);

	std::string speakerName_;
	GuiTextureBinding portrait_ {};
	TextureCoordDuo portraitUv_ {};
	std::string bodyMml_;
	std::vector<Text::TextRun> parsedRuns_;
	std::size_t totalCodepoints_ = 0;
	std::size_t revealedCodepoints_ = 0;
	float revealAccumulator_ = 0.0f;
	float typewriterSpeed_ = 45.0f;
	bool revealCompletedEmitted_ = false;

	std::vector<DialogueReply> replies_;
	int selectedReplyIndex_ = -1;
	int hoveredReplyIndex_ = -1;
	DialogueViewStyle style_;
	Text::MmlParser::ActionResolver actionResolver_;
	TextPainter textPainter_;
	TextMeasurer measurer_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEDIALOGUEVIEW_HPP
