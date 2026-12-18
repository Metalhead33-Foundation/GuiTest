#include "SphCocoaClipboard.hpp"
#import <Cocoa/Cocoa.h>
#include <cstring>

namespace Sph {
namespace {

NSString* pasteboardTypeFor(const std::string& format)
{
	if (format == ClipboardFormatText)
		return NSPasteboardTypeString;
	if (format == ClipboardFormatPng)
		return NSPasteboardTypePNG;
	return [NSString stringWithUTF8String:format.c_str()];
}

bool formatForPasteboardType(NSString* type, std::string& format)
{
	if (type == nil)
		return false;
	if ([type isEqualToString:NSPasteboardTypeString] || [type isEqualToString:NSPasteboardTypeRTF]
			|| [type isEqualToString:NSPasteboardTypeHTML]) {
		format = ClipboardFormatText;
		return type == NSPasteboardTypeString;
	}
	if ([type isEqualToString:NSPasteboardTypePNG]) {
		format = ClipboardFormatPng;
		return true;
	}
	const char* utf8 = [type UTF8String];
	if (utf8 == nullptr)
		return false;
	format = utf8;
	return !format.empty();
}

} // namespace

ClipboardPayload CocoaClipboard::read()
{
	ClipboardPayload payload;
	@autoreleasepool {
		NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
		NSArray* types = [pasteboard types];
		for (NSString* type in types) {
			std::string format;
			if (!formatForPasteboardType(type, format))
				continue;
			if (format == ClipboardFormatText) {
				NSString* text = [pasteboard stringForType:type];
				if (text != nil && [text length] > 0) {
					const char* utf8 = [text UTF8String];
					if (utf8 != nullptr)
						payload.setBytes(ClipboardFormatText,
							clipboardBytesFromString(std::string(utf8)));
				}
			} else {
				NSData* data = [pasteboard dataForType:type];
				if (data != nil && [data length] > 0) {
					const auto* bytes = static_cast<const std::uint8_t*>([data bytes]);
					payload.setBytes(format,
						std::vector<std::uint8_t>(bytes, bytes + [data length]));
				}
			}
		}
	}
	return payload;
}

bool CocoaClipboard::write(const ClipboardPayload& payload)
{
	@autoreleasepool {
		NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
		NSMutableArray* types = [NSMutableArray array];
		for (const ClipboardPayload::Entry& entry : payload.entries) {
			NSString* type = pasteboardTypeFor(entry.format);
			if (type != nil)
				[types addObject:type];
		}
		[pasteboard clearContents];
		if ([types count] == 0)
			return true;
		if (![pasteboard declareTypes:types owner:nil])
			return false;
		bool wrote = false;
		for (const ClipboardPayload::Entry& entry : payload.entries) {
			NSString* type = pasteboardTypeFor(entry.format);
			if (type == nil)
				continue;
			if (entry.format == ClipboardFormatText) {
				const std::string text = clipboardStringFromBytes(entry.data);
				NSString* string = [NSString stringWithUTF8String:text.c_str()];
				if (string != nil && [pasteboard setString:string forType:type])
					wrote = true;
			} else {
				NSData* data = [NSData dataWithBytes:entry.data.data() length:entry.data.size()];
				if (data != nil && [pasteboard setData:data forType:type])
					wrote = true;
			}
		}
		return wrote;
	}
}

} // namespace Sph
