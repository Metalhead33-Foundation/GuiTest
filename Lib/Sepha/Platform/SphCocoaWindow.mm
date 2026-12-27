/**
 * @file SphCocoaWindow.cpp
 * @brief The macOS backend: one `NSWindow` plus one local event monitor.
 *
 * @warning Not compiled on this repository's host. `Sepha.pro` adds this file inside a `macx`
 *          scope only, so it is verified by review.
 */
#include "SphCocoaWindow.hpp"
#include "SphCocoaClipboard.hpp"
#include <Sepha/Platform/SphScancode.hpp>
#import <Cocoa/Cocoa.h>
#include <cstdint>
#include <deque>
#include <stdexcept>
#include <string>
#include <string_view>


@interface SephaDraggingSource : NSObject <NSDraggingSource>
@property (nonatomic, assign) NSDragOperation allowedOperations;
@end
@implementation SephaDraggingSource
- (NSDragOperation)draggingSession:(NSDraggingSession*)session sourceOperationMaskForDraggingContext:(NSDraggingContext)context
{
	(void)session;
	(void)context;
	return self.allowedOperations;
}
- (void)draggingSession:(NSDraggingSession*)session endedAtPoint:(NSPoint)screenPoint operation:(NSDragOperation)operation
{
	(void)session;
	(void)screenPoint;
	(void)operation;
}
- (BOOL)ignoreModifierKeysForDraggingSession:(NSDraggingSession*)session
{
	(void)session;
	return YES;
}
@end

typedef void (*SephaTextInputCallback)(void* owner, const char* utf8, int32_t caret);

/**
 * @brief The `NSTextInputClient` view: AppKit resolves dead keys and input methods through it.
 *
 * The window's local event monitor calls `interpretKeyEvents:` on it for a key press while text
 * input is enabled; `insertText:` delivers the committed text and `setMarkedText:` the pre-edit,
 * both forwarded to the owning `CocoaWindow::Impl` through the two C callbacks.
 */
@interface SephaInputView : NSView <NSTextInputClient>
@property (nonatomic, assign) void* owner;
@property (nonatomic, assign) SephaTextInputCallback preeditCallback;
@property (nonatomic, assign) SephaTextInputCallback commitCallback;
@property (nonatomic, assign) NSRect caretRect;
- (void)clearMarkedText;
@end

@implementation SephaInputView {
	NSMutableString* _marked;
}

- (BOOL)acceptsFirstResponder
{
	return YES;
}

- (BOOL)hasMarkedText
{
	return _marked != nil && [_marked length] > 0;
}

- (NSRange)markedRange
{
	return [self hasMarkedText] ? NSMakeRange(0, [_marked length]) : NSMakeRange(NSNotFound, 0);
}

- (NSRange)selectedRange
{
	return NSMakeRange([self hasMarkedText] ? [_marked length] : 0, 0);
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange
        replacementRange:(NSRange)replacementRange
{
	(void)selectedRange;
	(void)replacementRange;
	NSString* text = [string isKindOfClass:[NSAttributedString class]] ? [string string]
		: (NSString*)string;
	if (_marked == nil) {
		_marked = [[NSMutableString alloc] init];
	}
	[_marked setString:text != nil ? text : @""];
	const char* utf8 = [text UTF8String];
	if (self.preeditCallback != nullptr) {
		self.preeditCallback(self.owner, utf8 != nullptr ? utf8 : "",
static_cast<int32_t>(utf8 != nullptr ? std::strlen(utf8) : 0));
	}
}

- (void)unmarkText
{
	if ([self hasMarkedText] && self.preeditCallback != nullptr) {
		self.preeditCallback(self.owner, "", -1);
	}
	[self clearMarkedText];
}

- (void)clearMarkedText
{
	if (_marked != nil) {
		[_marked setString:@""];
	}
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange
{
	(void)replacementRange;
	NSString* text = [string isKindOfClass:[NSAttributedString class]] ? [string string]
		: (NSString*)string;
	const char* utf8 = [text UTF8String];
	if (self.commitCallback != nullptr && utf8 != nullptr) {
		self.commitCallback(self.owner, utf8, -1);
	}
	[self clearMarkedText];
}

- (void)doCommandBySelector:(SEL)selector
{
	// Named keys already reach the host as `Key` events from the event monitor; nothing to add.
	(void)selector;
}

- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText
{
	return @[];
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range
		actualRange:(NSRangePointer)actualRange
{
	(void)range;
	(void)actualRange;
	return nil;
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point
{
	(void)point;
	return NSNotFound;
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange
{
	(void)range;
	(void)actualRange;
	NSWindow* window = [self window];
	if (window == nil) {
		return NSZeroRect;
	}
	NSRect rect = self.caretRect;
	if (rect.size.width <= 0.0 || rect.size.height <= 0.0) {
		rect = NSMakeRect(0.0, [self bounds].size.height - 16.0, 1.0, 16.0);
	}
	// View coordinates are top-left in Sepha's convention and bottom-left in AppKit's.
	const NSRect flipped = NSMakeRect(rect.origin.x,
[self bounds].size.height - rect.origin.y - rect.size.height, rect.size.width,
rect.size.height);
	const NSRect inWindow = [self convertRect:flipped toView:nil];
	return [window convertRectToScreen:inWindow];
}

- (void)dealloc
{
	[_marked release];
	[super dealloc];
}

@end

namespace Sph {
namespace {

/** @brief Maps a Cocoa hardware key code to Sepha's named keys. */
KeyCode keyCodeFromHardware(unsigned short key) noexcept
{
	switch (key) {
		case 0x35: return KeyCode::Escape;
		case 0x24: return KeyCode::Enter;
		case 0x4c: return KeyCode::Enter;      // keypad Enter
		case 0x30: return KeyCode::Tab;
		case 0x33: return KeyCode::Backspace;
		case 0x75: return KeyCode::Delete;     // forward delete
		case 0x72: return KeyCode::Insert;     // Help, where Insert lives on a PC keyboard
		case 0x73: return KeyCode::Home;
		case 0x77: return KeyCode::End;
		case 0x74: return KeyCode::PageUp;
		case 0x79: return KeyCode::PageDown;
		case 0x7b: return KeyCode::Left;
		case 0x7c: return KeyCode::Right;
		case 0x7d: return KeyCode::Down;
		case 0x7e: return KeyCode::Up;
		case 0x31: return KeyCode::Space;
		case 0x38: return KeyCode::LeftShift;
		case 0x3c: return KeyCode::RightShift;
		case 0x3b: return KeyCode::LeftControl;
		case 0x3e: return KeyCode::RightControl;
		case 0x3a: return KeyCode::LeftAlt;
		case 0x3d: return KeyCode::RightAlt;
		case 0x37: return KeyCode::LeftSuper;  // Command
		case 0x36: return KeyCode::RightSuper;
		case 0x39: return KeyCode::CapsLock;
		case 0x47: return KeyCode::NumLock;    // Clear
		case 0x6e: return KeyCode::Menu;
		case 0x7a: return KeyCode::F1;
		case 0x78: return KeyCode::F2;
		case 0x63: return KeyCode::F3;
		case 0x76: return KeyCode::F4;
		case 0x60: return KeyCode::F5;
		case 0x61: return KeyCode::F6;
		case 0x62: return KeyCode::F7;
		case 0x64: return KeyCode::F8;
		case 0x65: return KeyCode::F9;
		case 0x6d: return KeyCode::F10;
		case 0x67: return KeyCode::F11;
		case 0x6f: return KeyCode::F12;
		default: return KeyCode::Unknown;
	}
}

/** @brief Physical position of a macOS hardware key code. */
Scancode scancodeFromHardware(unsigned short key) noexcept
{
	switch (key) {
		case 0x00: return Scancode::A;
		case 0x01: return Scancode::S;
		case 0x02: return Scancode::D;
		case 0x03: return Scancode::F;
		case 0x04: return Scancode::H;
		case 0x05: return Scancode::G;
		case 0x06: return Scancode::Z;
		case 0x07: return Scancode::X;
		case 0x08: return Scancode::C;
		case 0x09: return Scancode::V;
		case 0x0B: return Scancode::B;
		case 0x0C: return Scancode::Q;
		case 0x0D: return Scancode::W;
		case 0x0E: return Scancode::E;
		case 0x0F: return Scancode::R;
		case 0x10: return Scancode::Y;
		case 0x11: return Scancode::T;
		case 0x12: return Scancode::D1;
		case 0x13: return Scancode::D2;
		case 0x14: return Scancode::D3;
		case 0x15: return Scancode::D4;
		case 0x16: return Scancode::D6;
		case 0x17: return Scancode::D5;
		case 0x18: return Scancode::Equal;
		case 0x19: return Scancode::D9;
		case 0x1A: return Scancode::D7;
		case 0x1B: return Scancode::Minus;
		case 0x1C: return Scancode::D8;
		case 0x1D: return Scancode::D0;
		case 0x1E: return Scancode::RightBracket;
		case 0x1F: return Scancode::O;
		case 0x20: return Scancode::U;
		case 0x21: return Scancode::LeftBracket;
		case 0x22: return Scancode::I;
		case 0x23: return Scancode::P;
		case 0x24: return Scancode::Enter;
		case 0x25: return Scancode::L;
		case 0x26: return Scancode::J;
		case 0x27: return Scancode::Apostrophe;
		case 0x28: return Scancode::K;
		case 0x29: return Scancode::Semicolon;
		case 0x2A: return Scancode::Backslash;
		case 0x2B: return Scancode::Comma;
		case 0x2C: return Scancode::Slash;
		case 0x2D: return Scancode::N;
		case 0x2E: return Scancode::M;
		case 0x2F: return Scancode::Period;
		case 0x30: return Scancode::Tab;
		case 0x31: return Scancode::Space;
		case 0x32: return Scancode::Grave;
		case 0x33: return Scancode::Backspace;
		case 0x35: return Scancode::Escape;
		case 0x36: return Scancode::RightSuper;
		case 0x37: return Scancode::LeftSuper;
		case 0x38: return Scancode::LeftShift;
		case 0x39: return Scancode::CapsLock;
		case 0x3A: return Scancode::LeftAlt;
		case 0x3B: return Scancode::LeftControl;
		case 0x3C: return Scancode::RightShift;
		case 0x3D: return Scancode::RightAlt;
		case 0x3E: return Scancode::RightControl;
		case 0x47: return Scancode::NumLock;
		case 0x4C: return Scancode::KpEnter;
		case 0x60: return Scancode::F5;
		case 0x61: return Scancode::F6;
		case 0x62: return Scancode::F7;
		case 0x63: return Scancode::F3;
		case 0x64: return Scancode::F8;
		case 0x65: return Scancode::F9;
		case 0x67: return Scancode::F11;
		case 0x6D: return Scancode::F10;
		case 0x6E: return Scancode::Menu;
		case 0x6F: return Scancode::F12;
		case 0x72: return Scancode::Insert;
		case 0x73: return Scancode::Home;
		case 0x74: return Scancode::PageUp;
		case 0x75: return Scancode::Delete;
		case 0x76: return Scancode::F4;
		case 0x77: return Scancode::End;
		case 0x78: return Scancode::F2;
		case 0x79: return Scancode::PageDown;
		case 0x7A: return Scancode::F1;
		case 0x7B: return Scancode::Left;
		case 0x7C: return Scancode::Right;
		case 0x7D: return Scancode::Down;
		case 0x7E: return Scancode::Up;
		case 0x7F: return Scancode::Pause;
		default: return Scancode::Unknown;
	}
}

/** @brief The modifiers a Cocoa event reports, as Sepha bits. */
KeyModifiers modifiersFromFlags(NSEventModifierFlags flags) noexcept
{
	KeyModifiers modifiers = 0;
	if ((flags & NSEventModifierFlagShift) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Shift);
	}
	if ((flags & NSEventModifierFlagControl) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Control);
	}
	if ((flags & NSEventModifierFlagOption) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Alt);
	}
	// Command is the macOS shortcut modifier, so it is the Super bit.
	if ((flags & NSEventModifierFlagCommand) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Super);
	}
	return modifiers;
}

/** @brief Appends one UTF-16 unit (with surrogate pairing) to a @ref TextEvent. */
void appendUtf16(TextEvent& text, char32_t codepoint) noexcept
{
	char bytes[4] = {};
	std::uint8_t length = 0;
	if (codepoint < 0x80) {
		bytes[0] = static_cast<char>(codepoint);
		length = 1;
	} else if (codepoint < 0x800) {
		bytes[0] = static_cast<char>(0xc0 | (codepoint >> 6));
		bytes[1] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 2;
	} else if (codepoint < 0x10000) {
		bytes[0] = static_cast<char>(0xe0 | (codepoint >> 12));
		bytes[1] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
		bytes[2] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 3;
	} else {
		bytes[0] = static_cast<char>(0xf0 | (codepoint >> 18));
		bytes[1] = static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f));
		bytes[2] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
		bytes[3] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 4;
	}
	for (std::uint8_t index = 0; index < length; ++index) {
		if (text.length < maxTextBytes) {
			text.text[text.length++] = bytes[index];
		}
	}
}

}
} // namespace Sph

/**
 * @brief Turns the window manager's close request into a Sepha event.
 *
 * Objective-C classes live at global scope, so this delegate cannot be inside `namespace Sph` and
 * cannot mention `CocoaWindow::Impl`. It calls back through a plain function pointer instead, which
 * keeps the two halves able to see each other in the right order.
 */
@interface SephaWindowDelegate : NSObject <NSWindowDelegate>
/** @brief The `CocoaWindow::Impl` that owns this delegate. */
@property (nonatomic, assign) void* owner;
/** @brief Called when the window is asked to close. */
@property (nonatomic, assign) void (*onClose)(void* owner);
/** @brief Called when the window's backing scale changes. */
@property (nonatomic, assign) void (*onScaleChange)(void* owner);
@end

@implementation SephaWindowDelegate
- (BOOL)windowShouldClose:(NSWindow*)sender
{
	(void)sender;
	if (self.onClose != nullptr) {
		self.onClose(self.owner);
	}
	// `NO`: the host decides when to destroy the window, not AppKit.
	return NO;
}
- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
	(void)notification;
	if (self.onScaleChange != nullptr) {
		self.onScaleChange(self.owner);
	}
}
@end

namespace Sph {

/** @brief The `NSWindow`, the monitor token and the input bookkeeping. */
struct CocoaWindow::Impl {
	/** @brief The window; released by this backend. */
	NSWindow* window = nil;
	/** @brief The close-request delegate; released by this backend. */
	SephaWindowDelegate* delegate = nil;
	/** @brief The token `removeMonitor:` needs. */
	id monitor = nil;
	/** @brief The `NSTextInputClient` view overlaid on the content view. */
	SephaInputView* inputView = nil;
	/** @brief Pre-edit sink for @ref inputView (a C function so the view needs no C++ type). */
	static void onInputPreedit(void* owner, const char* utf8, std::int32_t caret);
	/** @brief Commit sink for @ref inputView. */
	static void onInputCommit(void* owner, const char* utf8, std::int32_t caret);
	/** @brief Close-request sink for @ref delegate. */
	static void deliverCloseRequest(void* owner);
	/** @brief Backing-scale-change sink for @ref delegate. */
	static void deliverScaleChange(void* owner);
	/** @brief Queues a `TextEditing` event for @p text and @p caret (empty cancels the composition). */
	void queuePreedit(std::string_view text, std::int32_t caret);
	/** @brief Queues one `Text` event per UTF-8 code point of @p utf8. */
	void queueText(std::string_view utf8);
	/** @brief Owning object's state. */
	WindowState* state = nullptr;
	/** @brief Translated events waiting for the host. */
	std::deque<Event> ready;
	/** @brief Where the pointer was, so a move can report a delta. */
	int lastPointerX = 0;
	/** @brief See @ref lastPointerX. */
	int lastPointerY = 0;
	/** @brief True once a motion event has been seen. */
	bool hasPointer = false;
	/** @brief Owner window attached with `addChildWindow:`, or nil. */
	NSWindow* ownerWindow = nil;
	/** @brief Window this one is a modal sheet over, or nil. */
	NSWindow* modalParent = nil;
	/** @brief Active dragging source retained until the session ends. */
	id draggingSource = nil;

	/** @brief Translates one `NSEvent` into zero, one or two Sepha events. */
	void translate(NSEvent* event);
	/** @brief Translates a key press or release. */
	void translateKey(NSEvent* event, bool pressed);
	/** @brief Pointer position in client coordinates, origin at the top-left corner. */
	NSPoint clientPoint(NSEvent* event) const;
	/** @brief Turns a motion event into a @ref MouseMoveEvent. */
	void translateMove(NSEvent* event);
	/** @brief Turns a button event into a @ref MouseButtonEvent. */
	void translateButton(NSEvent* event, MouseButton button, bool pressed);
};

/** @brief The delegate's C callback: pushes one Quit and nothing else. */
void CocoaWindow::Impl::deliverCloseRequest(void* owner)
{
	auto* impl = static_cast<Impl*>(owner);
	if (impl == nullptr || impl->state == nullptr) {
		return;
	}
	impl->state->quitRequested = true;
	Event event;
	event.kind = EventKind::Quit;
	impl->ready.push_back(event);
}

/** @brief The delegate's C callback for a backing-scale change: updates the state and queues it. */
void CocoaWindow::Impl::deliverScaleChange(void* owner)
{
	auto* impl = static_cast<Impl*>(owner);
	if (impl == nullptr || impl->state == nullptr || impl->window == nil) {
		return;
	}
	const WindowScale next = normaliseScale(WindowScale {
		static_cast<float>([impl->window backingScaleFactor]), impl->state->scale.text });
	if (next.device == impl->state->scale.device) {
		return;
	}
	impl->state->scale = next;
	Event event;
	event.kind = EventKind::Window;
	event.window.kind = WindowEventKind::ScaleChanged;
	event.window.scale = next;
	impl->ready.push_back(event);
}

}

namespace Sph {

NSPoint CocoaWindow::Impl::clientPoint(NSEvent* event) const
{
	const NSPoint point = [event locationInWindow];
	const NSRect bounds = [[window contentView] bounds];
	// AppKit's origin is the bottom-left corner; Sepha's is the top-left one.
	return NSMakePoint(point.x, bounds.size.height - point.y);
}

void CocoaWindow::Impl::onInputPreedit(void* owner, const char* utf8, std::int32_t caret)
{
	auto* self = static_cast<Impl*>(owner);
	if (self == nullptr) {
		return;
	}
	self->queuePreedit(utf8 != nullptr ? std::string_view(utf8) : std::string_view(), caret);
}

void CocoaWindow::Impl::onInputCommit(void* owner, const char* utf8, std::int32_t)
{
	auto* self = static_cast<Impl*>(owner);
	if (self == nullptr || utf8 == nullptr) {
		return;
	}
	self->queuePreedit({}, -1);
	self->queueText(utf8);
}

void CocoaWindow::Impl::queuePreedit(std::string_view text, std::int32_t caret)
{
	Event event;
	event.kind = EventKind::TextEditing;
	std::size_t length = text.size();
	if (length > maxTextBytes) {
		length = maxTextBytes;
		while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xc0u) == 0x80u) {
			--length;
		}
	}
	if (length > 0) {
		std::memcpy(event.textEditing.text, text.data(), length);
	}
	event.textEditing.length = static_cast<std::uint8_t>(length);
	event.textEditing.cursor = caret;
	ready.push_back(event);
}

void CocoaWindow::Impl::queueText(std::string_view utf8)
{
	std::size_t offset = 0;
	while (offset < utf8.size()) {
		const unsigned char lead = static_cast<unsigned char>(utf8[offset]);
		std::size_t length = 1;
		if ((lead & 0x80u) == 0) {
			length = 1;
		} else if ((lead & 0xE0u) == 0xC0u) {
			length = 2;
		} else if ((lead & 0xF0u) == 0xE0u) {
			length = 3;
		} else if ((lead & 0xF8u) == 0xF0u) {
			length = 4;
		}
		if (offset + length > utf8.size()) {
			length = utf8.size() - offset;
		}
		if (length > maxTextBytes) {
			length = maxTextBytes;
		}
		Event event;
		event.kind = EventKind::Text;
		std::memcpy(event.text.text, utf8.data() + offset, length);
		event.text.text[length] = '\0';
		event.text.length = static_cast<std::uint8_t>(length);
		ready.push_back(event);
		offset += length;
	}
}

void CocoaWindow::Impl::translateKey(NSEvent* event, bool pressed)
{
	const KeyModifiers modifiers = modifiersFromFlags([event modifierFlags]);
	Event keyEvent;
	keyEvent.kind = EventKind::Key;
	keyEvent.key.code = keyCodeFromHardware([event keyCode]);
	keyEvent.key.scancode = scancodeFromHardware([event keyCode]);
	if (keyEvent.key.scancode == Scancode::Unknown) {
		keyEvent.key.scancode = scancodeFromKeyCode(keyEvent.key.code);
	}
	keyEvent.key.modifiers = modifiers;
	keyEvent.key.pressed = pressed;
	keyEvent.key.repeat = pressed && [event isARepeat] != 0;

	// The chord character comes from the user's layout, lower-cased for letters, so Command+C
	// reads as a chord rather than as a capital C.
	NSString* ignored = [event charactersIgnoringModifiers];
	if (pressed && ignored != nil && [ignored length] > 0) {
		const unichar unit = [ignored characterAtIndex:0];
		if (unit >= 'A' && unit <= 'Z') {
			keyEvent.key.character = static_cast<char32_t>(unit + 32);
		} else if (unit >= 0x20) {
			keyEvent.key.character = static_cast<char32_t>(unit);
		}
	}
	ready.push_back(keyEvent);

	if (!pressed || !state->textInputEnabled) {
		return;
	}
	// Command and Control are chords. Option is how a layout reaches a symbol, so it still types.
	if ((modifiers & static_cast<KeyModifiers>(KeyModifier::Super)) != 0
	    || (modifiers & static_cast<KeyModifiers>(KeyModifier::Control)) != 0) {
		return;
	}
	if (inputView != nil) {
		// AppKit's input context resolves dead keys and input methods through the
		// `NSTextInputClient` view: `insertText:` commits, `setMarkedText:` marks the pre-edit.
		[inputView interpretKeyEvents:[NSArray arrayWithObject:event]];
		return;
	}
	// `characters` is the composed string: dead keys and input methods are already resolved.
	NSString* characters = [event characters];
	if (characters == nil || [characters length] == 0) {
		return;
	}
	TextEvent text;
	for (NSUInteger index = 0; index < [characters length]; ++index) {
		const unichar unit = [characters characterAtIndex:index];
		char32_t codepoint = static_cast<char32_t>(unit);
		if (unit >= 0xd800 && unit <= 0xdbff && index + 1 < [characters length]) {
			const unichar low = [characters characterAtIndex:index + 1];
			if (low >= 0xdc00 && low <= 0xdfff) {
				codepoint = 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00);
				++index;
			}
		}
		if (codepoint < 0x20 || codepoint == 0x7f) {
			continue; // control characters are keys, not text
		}
		appendUtf16(text, codepoint);
	}
	if (text.length == 0) {
		return;
	}
	Event textEvent;
	textEvent.kind = EventKind::Text;
	textEvent.text = text;
	ready.push_back(textEvent);
}

void CocoaWindow::Impl::translateMove(NSEvent* event)
{
	const NSPoint point = clientPoint(event);
	const int x = static_cast<int>(point.x);
	const int y = static_cast<int>(point.y);
	Event move;
	move.kind = EventKind::MouseMove;
	move.mouseMove.x = x;
	move.mouseMove.y = y;
	move.mouseMove.dx = hasPointer ? x - lastPointerX : 0;
	move.mouseMove.dy = hasPointer ? y - lastPointerY : 0;
	move.mouseMove.modifiers = modifiersFromFlags([event modifierFlags]);
	lastPointerX = x;
	lastPointerY = y;
	hasPointer = true;
	ready.push_back(move);
}

void CocoaWindow::Impl::translateButton(NSEvent* event, MouseButton button, bool pressed)
{
	const NSPoint point = clientPoint(event);
	Event click;
	click.kind = EventKind::MouseButton;
	click.mouseButton.x = static_cast<int>(point.x);
	click.mouseButton.y = static_cast<int>(point.y);
	click.mouseButton.button = button;
	click.mouseButton.pressed = pressed;
	click.mouseButton.clicks = static_cast<std::uint8_t>([event clickCount]);
	click.mouseButton.modifiers = modifiersFromFlags([event modifierFlags]);
	ready.push_back(click);
}

}

namespace Sph {

void CocoaWindow::Impl::translate(NSEvent* event)
{
	switch ([event type]) {
		case NSEventTypeKeyDown: translateKey(event, true); break;
		case NSEventTypeKeyUp: translateKey(event, false); break;
		case NSEventTypeFlagsChanged: {
			// A modifier went down or up. Cocoa reports only the resulting flags, so the key code
			// names which modifier changed and the bits say in which direction.
			const KeyCode key = keyCodeFromHardware([event keyCode]);
			if (key == KeyCode::Unknown) {
				break;
			}
			const KeyModifiers modifiers = modifiersFromFlags([event modifierFlags]);
			bool pressed = true;
			switch (key) {
				case KeyCode::LeftShift:
				case KeyCode::RightShift:
					pressed = (modifiers
						   & static_cast<KeyModifiers>(KeyModifier::Shift)) != 0;
					break;
				case KeyCode::LeftControl:
				case KeyCode::RightControl:
					pressed = (modifiers
						   & static_cast<KeyModifiers>(KeyModifier::Control)) != 0;
					break;
				case KeyCode::LeftAlt:
				case KeyCode::RightAlt:
					pressed = (modifiers
						   & static_cast<KeyModifiers>(KeyModifier::Alt)) != 0;
					break;
				case KeyCode::LeftSuper:
				case KeyCode::RightSuper:
					pressed = (modifiers
						   & static_cast<KeyModifiers>(KeyModifier::Super)) != 0;
					break;
				default:
					break; // Caps Lock and friends toggle on
			}
			Event keyEvent;
			keyEvent.kind = EventKind::Key;
			keyEvent.key.code = key;
			keyEvent.key.scancode = scancodeFromHardware([event keyCode]);
			keyEvent.key.modifiers = modifiers;
			keyEvent.key.pressed = pressed;
			ready.push_back(keyEvent);
			break;
		}
		case NSEventTypeMouseMoved:
		case NSEventTypeLeftMouseDragged:
		case NSEventTypeRightMouseDragged:
		case NSEventTypeOtherMouseDragged:
			translateMove(event);
			break;
		case NSEventTypeLeftMouseDown: translateButton(event, MouseButton::Left, true); break;
		case NSEventTypeLeftMouseUp: translateButton(event, MouseButton::Left, false); break;
		case NSEventTypeRightMouseDown: translateButton(event, MouseButton::Right, true); break;
		case NSEventTypeRightMouseUp: translateButton(event, MouseButton::Right, false); break;
		case NSEventTypeOtherMouseDown: translateButton(event, MouseButton::Middle, true); break;
		case NSEventTypeOtherMouseUp: translateButton(event, MouseButton::Middle, false); break;
		case NSEventTypeScrollWheel: {
			const NSPoint point = clientPoint(event);
			Event wheel;
			wheel.kind = EventKind::MouseWheel;
			wheel.mouseWheel.x = static_cast<int>(point.x);
			wheel.mouseWheel.y = static_cast<int>(point.y);
			float deltaY = static_cast<float>([event scrollingDeltaY]);
			float deltaX = static_cast<float>([event scrollingDeltaX]);
			if ([event hasPreciseScrollingDeltas] == NO) {
				// A line-based wheel reports roughly three lines per detent.
				deltaY /= 3.0f;
				deltaX /= 3.0f;
			}
			wheel.mouseWheel.deltaY = deltaY;
			wheel.mouseWheel.deltaX = deltaX;
			wheel.mouseWheel.modifiers = modifiersFromFlags([event modifierFlags]);
			ready.push_back(wheel);
			break;
		}
		case NSEventTypeMagnify: {
			const NSPoint point = clientPoint(event);
			Event gesture;
			gesture.kind = EventKind::Gesture;
			gesture.gesture.kind = GestureKind::Pinch;
			gesture.gesture.x = static_cast<int>(point.x);
			gesture.gesture.y = static_cast<int>(point.y);
			gesture.gesture.scale = 1.0f + static_cast<float>([event magnification]);
			gesture.gesture.fingers = 2;
			gesture.gesture.modifiers = modifiersFromFlags([event modifierFlags]);
			ready.push_back(gesture);
			break;
		}
		case NSEventTypeRotate: {
			const NSPoint point = clientPoint(event);
			Event gesture;
			gesture.kind = EventKind::Gesture;
			gesture.gesture.kind = GestureKind::Rotate;
			gesture.gesture.x = static_cast<int>(point.x);
			gesture.gesture.y = static_cast<int>(point.y);
			// AppKit reports degrees; Sepha's rotation is radians.
			gesture.gesture.rotation = static_cast<float>([event rotation]) * 0.017453292519943295f;
			gesture.gesture.fingers = 2;
			gesture.gesture.modifiers = modifiersFromFlags([event modifierFlags]);
			ready.push_back(gesture);
			break;
		}
		case NSEventTypeSwipe: {
			const NSPoint point = clientPoint(event);
			Event gesture;
			gesture.kind = EventKind::Gesture;
			gesture.gesture.kind = GestureKind::Swipe;
			gesture.gesture.x = static_cast<int>(point.x);
			gesture.gesture.y = static_cast<int>(point.y);
			gesture.gesture.deltaX = static_cast<float>([event deltaX]);
			gesture.gesture.deltaY = static_cast<float>([event deltaY]);
			gesture.gesture.fingers = 2;
			gesture.gesture.modifiers = modifiersFromFlags([event modifierFlags]);
			ready.push_back(gesture);
			break;
		}
		case NSEventTypeSmartMagnify: {
			const NSPoint point = clientPoint(event);
			Event gesture;
			gesture.kind = EventKind::Gesture;
			gesture.gesture.kind = GestureKind::DoubleTap;
			gesture.gesture.x = static_cast<int>(point.x);
			gesture.gesture.y = static_cast<int>(point.y);
			gesture.gesture.fingers = 2;
			gesture.gesture.modifiers = modifiersFromFlags([event modifierFlags]);
			ready.push_back(gesture);
			break;
		}
		default:
			break;
	}
}

}

namespace Sph {

CocoaWindow::CocoaWindow(const WindowDescriptor& descriptor)
	: impl_(std::make_unique<Impl>()), state_(windowStateFrom(descriptor))
{
	impl_->state = &state_;
	// A window can only become key, and only receive events, in an application that has been
	// brought up; a command-line tool starts with neither.
	[NSApplication sharedApplication];
	[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
	[NSApp finishLaunching];

	// AppKit measures in points and the descriptor asked in pixels, so divide by the scale of the
	// screen the window will appear on.
	const CGFloat scale = [[NSScreen mainScreen] backingScaleFactor];
	state_.scale = normaliseScale(WindowScale { static_cast<float>(scale), 1.0f });
	const CGFloat width =
		static_cast<CGFloat>(state_.size.width > 0 ? state_.size.width : 1) / scale;
	const CGFloat height =
		static_cast<CGFloat>(state_.size.height > 0 ? state_.size.height : 1) / scale;
	NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
		| NSWindowStyleMaskMiniaturizable;
	if (descriptor.resizable) {
		style |= NSWindowStyleMaskResizable;
	}
	impl_->window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
						  styleMask:style
						    backing:NSBackingStoreBuffered
						      defer:NO];
	if (impl_->window == nil) {
		throw std::runtime_error("Sph::CocoaWindow: NSWindow could not be created");
	}
	[impl_->window setReleasedWhenClosed:NO]; // the destructor owns the lifetime

	impl_->delegate = [[SephaWindowDelegate alloc] init];
	impl_->delegate.owner = impl_.get();
	impl_->delegate.onClose = &CocoaWindow::Impl::deliverCloseRequest;
	impl_->delegate.onScaleChange = &CocoaWindow::Impl::deliverScaleChange;
	[impl_->window setDelegate:impl_->delegate];

	// The `NSTextInputClient` view: a transparent subview over the content view that receives
	// `interpretKeyEvents:` so AppKit's input context can hand over marked text and commits.
	if (NSView* content = [impl_->window contentView]) {
		SephaInputView* view = [[SephaInputView alloc] initWithFrame:[content bounds]];
		[view setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
		[view setOwner:impl_.get()];
		[view setPreeditCallback:&CocoaWindow::Impl::onInputPreedit];
		[view setCommitCallback:&CocoaWindow::Impl::onInputCommit];
		[content addSubview:view];
		impl_->inputView = view;
	}

	// One monitor sees this window's input without the host subclassing a view or touching its
	// responder chain.
	auto* impl = impl_.get();
	const NSEventMask mask = NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged
		| NSEventMaskMouseMoved | NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDragged
		| NSEventMaskOtherMouseDragged | NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp
		| NSEventMaskRightMouseDown | NSEventMaskRightMouseUp | NSEventMaskOtherMouseDown
		| NSEventMaskOtherMouseUp | NSEventMaskScrollWheel | NSEventMaskMagnify
		| NSEventMaskRotate | NSEventMaskSwipe | NSEventMaskSmartMagnify;
	impl->monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask
							     handler:^NSEvent*(NSEvent* event) {
		if ([event window] != impl->window) {
			return event;
		}
		impl->translate(event);
		// Keys and the wheel are ours alone; everything else keeps its AppKit path so dragging a
		// window by its title bar and the frame's own handling still work.
		const NSEventType type = [event type];
		if (type == NSEventTypeKeyDown || type == NSEventTypeKeyUp
		    || type == NSEventTypeFlagsChanged || type == NSEventTypeScrollWheel
		    || type == NSEventTypeMagnify || type == NSEventTypeRotate
		    || type == NSEventTypeSwipe || type == NSEventTypeSmartMagnify) {
			return nil;
		}
		return event;
	}];

	setTitle(descriptor.title);
	if (state_.position.x >= 0 && state_.position.y >= 0) {
		move(state_.position);
	}
	if (state_.visible) {
		show();
	}
	if (state_.fullscreen) {
		setFullscreen(true);
	}
}

CocoaWindow::~CocoaWindow()
{
	if (impl_ == nullptr) {
		return;
	}
	// The monitor has to go before the object it calls back into.
	if (impl_->monitor != nil) {
		[NSEvent removeMonitor:impl_->monitor];
		impl_->monitor = nil;
	}
	if (impl_->window != nil) {
		[impl_->window setDelegate:nil];
		[impl_->window close];
		[impl_->window release];
		impl_->window = nil;
	}
	if (impl_->draggingSource != nil) {
		[impl_->draggingSource release];
		impl_->draggingSource = nil;
	}
	if (impl_->delegate != nil) {
		[impl_->delegate release];
		impl_->delegate = nil;
	}
}

const char* CocoaWindow::backendName() const noexcept
{
	return "cocoa";
}

Kld::WindowSystem CocoaWindow::system() const noexcept
{
	return Kld::WindowSystem::Cocoa;
}

bool CocoaWindow::isValid() const noexcept
{
	return impl_ != nullptr && impl_->window != nil;
}

Kld::SystemWindowInfo CocoaWindow::nativeWindowInfo() const
{
	Kld::SystemWindowInfo info;
	if (!isValid()) {
		info.unsupportedReason = "the Cocoa window was not created";
		return info;
	}
	info.system = Kld::WindowSystem::Cocoa;
	info.window = impl_->window;
	return info;
}

}


namespace Sph {

Extent CocoaWindow::clientSize() const
{
	if (!isValid()) {
		return state_.size;
	}
	NSView* content = [impl_->window contentView];
	const NSRect pixels = [content convertRectToBacking:[content bounds]];
	return Extent { static_cast<int>(pixels.size.width),
			static_cast<int>(pixels.size.height) };
}

WindowScale CocoaWindow::scale() const
{
	if (!isValid()) {
		return state_.scale;
	}
	return normaliseScale(
		WindowScale { static_cast<float>([impl_->window backingScaleFactor]), state_.scale.text });
}

void CocoaWindow::resize(const Extent& size)
{
	if (!isValid()) {
		return;
	}
	state_.size = size;
	const CGFloat scale = [impl_->window backingScaleFactor];
	[impl_->window setContentSize:NSMakeSize(
		static_cast<CGFloat>(size.width > 0 ? size.width : 1) / scale,
		static_cast<CGFloat>(size.height > 0 ? size.height : 1) / scale)];
}

Position CocoaWindow::position() const
{
	if (!isValid()) {
		return state_.position;
	}
	const NSRect frame = [impl_->window frame];
	const NSRect screen = [[impl_->window screen] frame];
	// Cocoa's screen origin is the bottom-left corner; Sepha's is the top-left one.
	const CGFloat flipped = screen.size.height - (frame.origin.y + frame.size.height);
	return Position { static_cast<int>(frame.origin.x), static_cast<int>(flipped) };
}

void CocoaWindow::move(const Position& position)
{
	if (!isValid()) {
		return;
	}
	state_.position = position;
	const NSRect frame = [impl_->window frame];
	const NSRect screen = [[impl_->window screen] frame];
	const CGFloat flipped =
		screen.size.height - (static_cast<CGFloat>(position.y) + frame.size.height);
	[impl_->window setFrameOrigin:NSMakePoint(static_cast<CGFloat>(position.x), flipped)];
}

void CocoaWindow::setTitle(std::string_view title)
{
	if (!isValid()) {
		return;
	}
	state_.title.assign(title);
	NSString* text = [[NSString alloc] initWithBytes:state_.title.data()
						  length:state_.title.size()
						encoding:NSUTF8StringEncoding];
	[impl_->window setTitle:(text != nil ? text : @"")];
	[text release];
}

void CocoaWindow::show()
{
	if (!isValid()) {
		return;
	}
	state_.visible = true;
	[impl_->window makeKeyAndOrderFront:nil];
	[NSApp activateIgnoringOtherApps:YES];
}

void CocoaWindow::hide()
{
	if (!isValid()) {
		return;
	}
	state_.visible = false;
	[impl_->window orderOut:nil];
}

bool CocoaWindow::isVisible() const
{
	return state_.visible;
}

void CocoaWindow::setFullscreen(bool fullscreen)
{
	if (!isValid() || state_.fullscreen == fullscreen) {
		return;
	}
	state_.fullscreen = fullscreen;
	// AppKit's fullscreen is a space transition, so it completes asynchronously; the flag kept here
	// is the *request*, and `toggleFullScreen:` already knows the current state.
	const bool isFullscreen = ([impl_->window styleMask] & NSWindowStyleMaskFullScreen) != 0;
	if (isFullscreen != fullscreen) {
		[impl_->window toggleFullScreen:nil];
	}
}

bool CocoaWindow::isFullscreen() const
{
	return state_.fullscreen;
}

void CocoaWindow::setCursorVisible(bool visible)
{
	state_.cursorVisible = visible;
	if (visible) {
		[NSCursor unhide];
	} else {
		[NSCursor hide];
	}
}

Clipboard* CocoaWindow::clipboard()
{
	if (!clipboard_)
		clipboard_ = std::make_unique<CocoaClipboard>();
	return clipboard_.get();
}

bool CocoaWindow::beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
{
	if (!isValid() || impl_ == nullptr || impl_->window == nil)
		return false;
	NSView* view = [impl_->window contentView];
	if (view == nil)
		return false;
	@autoreleasepool {
		NSPasteboardItem* item = [[[NSPasteboardItem alloc] init] autorelease];
		bool wrote = false;
		for (const ClipboardPayload::Entry& entry : payload.entries) {
			if (entry.format == ClipboardFormatText) {
				const std::string text = clipboardStringFromBytes(entry.data);
				NSString* string = [NSString stringWithUTF8String:text.c_str()];
				if (string != nil && [item setString:string forType:NSPasteboardTypeString])
					wrote = true;
				continue;
			}
			NSString* type = entry.format == ClipboardFormatPng ? NSPasteboardTypePNG
				: [NSString stringWithUTF8String:entry.format.c_str()];
			if (type == nil)
				continue;
			NSData* data = [NSData dataWithBytes:entry.data.data() length:entry.data.size()];
			if (data != nil && [item setData:data forType:type])
				wrote = true;
		}
		if (!wrote)
			return false;
		NSDraggingItem* draggingItem = [[[NSDraggingItem alloc] initWithPasteboardWriter:item] autorelease];
		[draggingItem setDraggingFrame:NSMakeRect(0.0, 0.0, 1.0, 1.0) contents:nil];
		NSArray* items = [NSArray arrayWithObject:draggingItem];
		NSEvent* event = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
			location:NSMakePoint(0.0, 0.0) modifierFlags:0
			timestamp:[[NSProcessInfo processInfo] systemUptime]
			windowNumber:[impl_->window windowNumber] context:nil eventNumber:0 clickCount:1 pressure:1.0f];
		SephaDraggingSource* source = [[SephaDraggingSource alloc] init];
		NSDragOperation operations = 0;
		if ((allowedEffects & 1u) != 0)
			operations |= NSDragOperationCopy;
		if ((allowedEffects & 2u) != 0)
			operations |= NSDragOperationMove;
		if ((allowedEffects & 4u) != 0)
			operations |= NSDragOperationLink;
		source.allowedOperations = operations != 0 ? operations : NSDragOperationCopy;
		if (impl_->draggingSource != nil) {
			[impl_->draggingSource release];
			impl_->draggingSource = nil;
		}
		impl_->draggingSource = [source retain];
		NSDraggingSession* session = [view beginDraggingSessionWithItems:items event:event source:source];
		[source release];
		return session != nil;
	}
}

void CocoaWindow::setOwner(Window* owner)
{
	state_.owner = owner;
	if (impl_ == nullptr || impl_->window == nil)
		return;
	if (impl_->ownerWindow != nil) {
		[impl_->ownerWindow removeChildWindow:impl_->window];
		impl_->ownerWindow = nil;
	}
	if (owner != nullptr) {
		const Kld::SystemWindowInfo info = owner->nativeWindowInfo();
		NSWindow* parent = (__bridge NSWindow*)info.window;
		if (parent != nil) {
			[parent addChildWindow:impl_->window ordered:NSWindowAbove];
			impl_->ownerWindow = parent;
		}
	}
}

Window* CocoaWindow::owner() const
{
	return state_.owner;
}

void CocoaWindow::setModal(bool modal)
{
	state_.modal = modal;
	if (impl_ == nullptr || impl_->window == nil)
		return;
	if (modal) {
		NSWindow* parent = impl_->ownerWindow;
		if (parent == nil && state_.owner != nullptr) {
			const Kld::SystemWindowInfo info = state_.owner->nativeWindowInfo();
			parent = (__bridge NSWindow*)info.window;
		}
		if (parent != nil && impl_->modalParent == nil) {
			[parent beginSheet:impl_->window completionHandler:nil];
			impl_->modalParent = parent;
		} else if (parent == nil) {
			[impl_->window setLevel:NSModalPanelWindowLevel];
		}
	} else {
		if (impl_->modalParent != nil) {
			[impl_->modalParent endSheet:impl_->window];
			impl_->modalParent = nil;
		} else {
			[impl_->window setLevel:NSNormalWindowLevel];
		}
	}
}

bool CocoaWindow::isModal() const
{
	return state_.modal;
}

void CocoaWindow::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
	if (!enabled && impl_ != nullptr && impl_->inputView != nil) {
		[impl_->inputView unmarkText];
	}
}

void CocoaWindow::setTextInputCursor(const TextInputCursor& cursor)
{
	if (impl_ == nullptr || impl_->inputView == nil) {
		return;
	}
	[impl_->inputView setCaretRect:NSMakeRect(cursor.x, cursor.y, 1.0,
							  cursor.height > 0 ? cursor.height : 16.0)];
}

bool CocoaWindow::supportsTextComposition() const
{
	return impl_ != nullptr && impl_->inputView != nil;
}

void CocoaWindow::injectEvent(const Event& event)
{
	if (impl_ != nullptr) {
		impl_->ready.push_back(event);
	}
}

bool CocoaWindow::pollEvent(Event& event)
{
	if (!isValid()) {
		return false;
	}
	if (impl_->ready.empty()) {
		// Give AppKit one chance to deliver something; the monitor fills `ready` as a side effect.
		NSEvent* pending = [NSApp nextEventMatchingMask:NSEventMaskAny
						     untilDate:[NSDate distantPast]
							inMode:NSDefaultRunLoopMode
						       dequeue:YES];
		if (pending != nil) {
			[NSApp sendEvent:pending];
		}
	}
	if (impl_->ready.empty()) {
		return false;
	}
	event = impl_->ready.front();
	impl_->ready.pop_front();
	return true;
}

void CocoaWindow::waitForEvents(int timeoutMilliseconds)
{
	if (!isValid() || !impl_->ready.empty()) {
		return;
	}
	NSDate* deadline = timeoutMilliseconds < 0
		? [NSDate distantFuture]
		: [NSDate dateWithTimeIntervalSinceNow:static_cast<NSTimeInterval>(timeoutMilliseconds)
						  / 1000.0];
	NSEvent* pending = [NSApp nextEventMatchingMask:NSEventMaskAny
					     untilDate:deadline
						inMode:NSDefaultRunLoopMode
					       dequeue:YES];
	if (pending != nil) {
		[NSApp sendEvent:pending];
	}
}

void CocoaWindow::requestClose()
{
	if (!isValid()) {
		return;
	}
	// Deliberately not `performClose:`: that runs the delegate, and the delegate's whole answer is
	// "ask the host". This *is* the host asking.
	state_.quitRequested = true;
	Event event;
	event.kind = EventKind::Quit;
	impl_->ready.push_back(event);
}

}
