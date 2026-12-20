/**
 * @file SphCocoaPlatformServices.mm
 * @brief The macOS platform-service adapter (verified by review; `macx`-only).
 */
#include <Sepha/Platform/SphCocoaPlatformServices.hpp>
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#import <Cocoa/Cocoa.h>
#include <string>
#include <vector>

namespace Sph {

CocoaPlatformServices::CocoaPlatformServices() = default;

std::vector<MonitorInfo> CocoaPlatformServices::monitors() const
{
	std::vector<MonitorInfo> monitors;
	@autoreleasepool {
		NSArray<NSScreen*>* screens = [NSScreen screens];
		// Cocoa's origin is the primary screen's bottom-left corner; Sepha's is the top-left.
		CGFloat primaryHeight = 0.0;
		if ([screens count] > 0) {
			primaryHeight = [[screens objectAtIndex:0] frame].size.height;
		}
		for (NSUInteger index = 0; index < [screens count]; ++index) {
			NSScreen* screen = [screens objectAtIndex:index];
			const NSRect frame = [screen frame];
			const NSRect visible = [screen visibleFrame];
			MonitorInfo entry;
			entry.id = std::to_string(static_cast<unsigned long long>(index));
			entry.name = entry.id;
			entry.position = Position { static_cast<int>(frame.origin.x),
				static_cast<int>(primaryHeight - (frame.origin.y + frame.size.height)) };
			entry.size = Extent { static_cast<int>(frame.size.width),
				static_cast<int>(frame.size.height) };
			entry.workAreaPosition = Position { static_cast<int>(visible.origin.x),
				static_cast<int>(primaryHeight - (visible.origin.y + visible.size.height)) };
			entry.workAreaSize = Extent { static_cast<int>(visible.size.width),
				static_cast<int>(visible.size.height) };
			entry.scale = static_cast<float>([screen backingScaleFactor]);
			entry.primary = index == 0;
			applyNetWorkArea(entry, entry.workAreaPosition.x, entry.workAreaPosition.y,
					entry.workAreaSize.width, entry.workAreaSize.height);
			monitors.push_back(entry);
		}
	}
	return monitors;
}

PowerStatus CocoaPlatformServices::powerStatus() const
{
	PowerStatus status;
	// Battery level needs IOKit, which this adapter does not link; the low-power flag and the AC
	// assumption come from AppKit.
	status.source = PowerSource::Ac;
	status.batteryPercent = 1.0f;
#if defined(MAC_OS_X_VERSION_12_0) && MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_12_0
	if (@available(macOS 12.0, *)) {
		status.lowPower = [[NSProcessInfo processInfo] isLowPowerModeEnabled];
	}
#endif
	return status;
}

void CocoaPlatformServices::updateTrayItem(const TrayItem& item)
{
	// Bookkeeping only: an `NSStatusItem` has to be created on the main thread with an application
	// delegate; that belongs to the host, not to a service object.
	upsertTrayItem(trayItems_, item);
}

bool CocoaPlatformServices::removeTrayItem(std::string_view id)
{
	return eraseTrayItem(trayItems_, id);
}

NativeDialogResult CocoaPlatformServices::showNativeDialog(const NativeDialogRequest& request)
{
	NativeDialogResult result;
	@autoreleasepool {
		NSString* title = request.title.empty() ? nil
			: [NSString stringWithUTF8String:request.title.c_str()];
		switch (request.kind) {
		case NativeDialogKind::FileOpen:
		case NativeDialogKind::FolderOpen: {
			NSOpenPanel* panel = [NSOpenPanel openPanel];
			[panel setCanChooseFiles:request.kind == NativeDialogKind::FileOpen];
			[panel setCanChooseDirectories:request.kind == NativeDialogKind::FolderOpen];
			[panel setAllowsMultipleSelection:request.multiple];
			if (!request.initialPath.empty()) {
				NSString* start = [NSString stringWithUTF8String:request.initialPath.c_str()];
				if (start != nil) {
					[panel setDirectoryURL:[NSURL fileURLWithPath:start]];
				}
			}
			if ([panel runModal] == NSModalResponseOK) {
				result.accepted = true;
				for (NSURL* url in [panel URLs]) {
					const char* path = [[url path] UTF8String];
					if (path != nullptr) {
						result.paths.emplace_back(path);
					}
				}
			}
			break;
		}
		case NativeDialogKind::FileSave: {
			NSSavePanel* panel = [NSSavePanel savePanel];
			if (title != nil) {
				[panel setTitle:title];
			}
			if ([panel runModal] == NSModalResponseOK) {
				result.accepted = true;
				const char* path = [[[panel URL] path] UTF8String];
				if (path != nullptr) {
					result.paths.emplace_back(path);
				}
			}
			break;
		}
		case NativeDialogKind::Message: {
			NSAlert* alert = [[[NSAlert alloc] init] autorelease];
			[alert setMessageText:title != nil ? title : @""];
			const NSModalResponse response = [alert runModal];
			result.messageResult = static_cast<std::uint32_t>(response);
			result.accepted = response == NSAlertFirstButtonReturn;
			break;
		}
		case NativeDialogKind::Color:
		case NativeDialogKind::Font:
			// The colour and font pickers are modeless panels on macOS, owned by the host.
			break;
		}
	}
	return result;
}

} // namespace Sph
