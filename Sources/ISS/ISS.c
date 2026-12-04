#include "include/ISS.h"
#include "cgs_private.h"
#include "event_serialize.h"

#include <mach/mach_time.h>
#include <os/log.h>
#include <stdlib.h>
#include <string.h>

// The space state of the display under the cursor
typedef struct {
    unsigned int currentIndex;
    unsigned int spaceCount;
    CGSSpaceID currentSpace;
    CGSSpaceID leftSpace;  // 0 at the first space
    CGSSpaceID rightSpace; // 0 at the last space
} ISSSpaceInfo;

static os_log_t swipeLog = NULL;

static CFMachPortRef globalTap = NULL;

static bool overlayDetectionEnabled = false;

static bool swipeOverrideEnabled = false;
static bool swipeTracking = false;
static bool swipeFired = false;

// Our macOS 27 swipes re-enter the tap with sourcePid == 0, so they carry this tag instead
static const int64_t kSyntheticEventTag = 0x495353; // "ISS"

// A swipe whose ended event never reached us would otherwise swallow every later trackpad gesture
static const CFTimeInterval kStaleSwipeTimeout = 1.0;
static CFAbsoluteTime lastSwipeEventTime = 0;

static ISSSwitchCallback switchCallback = NULL;
static ISSSwitchWillPostCallback switchWillPostCallback = NULL;

// A switch is confirmed by a space-change notification ~50ms after we post it,
// and only then does CGS report the new space. Switching again before that
// computes from the old space and can overshoot past the first or last one,
// which on macOS 27 shows a black space until the Dock bounces back. So only
// one switch is in flight; one still unconfirmed after kPendingSwitchTimeout is
// assumed dropped by the Dock.
// Smooth mode at velocity 15 confirms ~410ms after posting, so leave room above that.
static const CFTimeInterval kPendingSwitchTimeout = 1.0;
static CFAbsoluteTime pendingSwitchTime = 0; // 0 when no switch is in flight

static bool cgs_symbols_available(void) {
    return (&CGSMainConnectionID != NULL) &&
           (&CGSGetActiveSpace != NULL) &&
           (&CGSCopyManagedDisplaySpaces != NULL);
}

static bool get_space_id(const void *spaceValue, CGSSpaceID *outID) {
    if (!spaceValue || CFGetTypeID(spaceValue) != CFDictionaryGetTypeID()) {
        return false;
    }
    CFNumberRef idNumber = CFDictionaryGetValue(spaceValue, CFSTR("id64"));
    return idNumber && CFGetTypeID(idNumber) == CFNumberGetTypeID() &&
           CFNumberGetValue(idNumber, kCFNumberSInt64Type, outID);
}

static bool extract_space_info_from_display(CFDictionaryRef displayDict,
                                            CGSSpaceID globalActiveSpace,
                                            ISSSpaceInfo *outInfo) {
    CFArrayRef spaces = CFDictionaryGetValue(displayDict, CFSTR("Spaces"));
    if (!spaces || CFGetTypeID(spaces) != CFArrayGetTypeID()) {
        return false;
    }

    // The display's own current space is more accurate than the global one
    CGSSpaceID activeSpace = 0;
    if (!get_space_id(CFDictionaryGetValue(displayDict, CFSTR("Current Space")), &activeSpace) ||
        activeSpace == 0) {
        activeSpace = globalActiveSpace;
    }

    unsigned int spaceCount = 0;
    bool foundActive = false;
    CGSSpaceID previousSpace = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(spaces); i++) {
        CGSSpaceID spaceID = 0;
        if (!get_space_id(CFArrayGetValueAtIndex(spaces, i), &spaceID)) {
            continue;
        }
        if (!foundActive && spaceID == activeSpace) {
            outInfo->currentIndex = spaceCount;
            outInfo->currentSpace = spaceID;
            outInfo->leftSpace = previousSpace;
            foundActive = true;
        } else if (foundActive && outInfo->rightSpace == 0) {
            outInfo->rightSpace = spaceID;
        }
        previousSpace = spaceID;
        spaceCount++;
    }

    outInfo->spaceCount = spaceCount;
    return foundActive;
}

bool iss_space_position_in_display(CFDictionaryRef display, uint64_t globalActiveSpace,
                                   unsigned int *outIndex, unsigned int *outCount) {
    ISSSpaceInfo info;
    memset(&info, 0, sizeof(info));
    if (!display || CFGetTypeID(display) != CFDictionaryGetTypeID() ||
        !extract_space_info_from_display(display, globalActiveSpace, &info)) {
        return false;
    }
    *outIndex = info.currentIndex;
    *outCount = info.spaceCount;
    return true;
}

static CFStringRef copy_cursor_display_uuid(void) {
    CGEventRef event = CGEventCreate(NULL);
    if (!event) {
        return NULL;
    }
    CGPoint cursorLocation = CGEventGetLocation(event);
    CFRelease(event);

    CGDirectDisplayID display = 0;
    uint32_t displayCount = 0;
    if (CGGetDisplaysWithPoint(cursorLocation, 1, &display, &displayCount) != kCGErrorSuccess || displayCount == 0) {
        return NULL;
    }

    CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(display);
    if (!uuid) {
        return NULL;
    }
    CFStringRef uuidString = CFUUIDCreateString(NULL, uuid);
    CFRelease(uuid);
    return uuidString;
}

static CFDictionaryRef find_display_dict(CFArrayRef displays, CFStringRef identifier) {
    CFDictionaryRef firstDisplay = NULL;
    for (CFIndex i = 0; i < CFArrayGetCount(displays); i++) {
        CFDictionaryRef displayDict = CFArrayGetValueAtIndex(displays, i);
        if (!displayDict || CFGetTypeID(displayDict) != CFDictionaryGetTypeID()) {
            continue;
        }
        if (!firstDisplay) {
            firstDisplay = displayDict;
        }
        if (!identifier) {
            break;
        }

        CFStringRef displayIdentifier = CFDictionaryGetValue(displayDict, CFSTR("Display Identifier"));
        if (displayIdentifier && CFGetTypeID(displayIdentifier) == CFStringGetTypeID() &&
            CFEqual(displayIdentifier, identifier)) {
            return displayDict;
        }
    }
    return firstDisplay;
}

static bool load_space_info(ISSSpaceInfo *info) {
    memset(info, 0, sizeof(*info));

    if (!cgs_symbols_available()) {
        os_log_error(swipeLog, "required CGS symbols missing");
        return false;
    }

    CGSConnectionID connection = CGSMainConnectionID();
    if (connection == 0) {
        os_log_error(swipeLog, "CGSMainConnectionID returned 0");
        return false;
    }

    // Only a fallback for a display without its own current space, so 0 isn't fatal
    CGSSpaceID activeSpace = CGSGetActiveSpace(connection);
    if (activeSpace == 0) {
        os_log_debug(swipeLog, "CGSGetActiveSpace returned 0");
    }

    CFStringRef displayIdentifier = copy_cursor_display_uuid();

    CFArrayRef displays = CGSCopyManagedDisplaySpaces(connection);

    bool success = false;
    if (displays) {
        CFDictionaryRef display = find_display_dict(displays, displayIdentifier);
        success = display && extract_space_info_from_display(display, activeSpace, info);
        CFRelease(displays);
    }
    if (displayIdentifier) {
        CFRelease(displayIdentifier);
    }
    return success;
}

static void scan_dock_window_list(CFArrayRef windowList,
                                  int *outLayer18Count,
                                  int *outLayer20Count) {
    *outLayer18Count = 0;
    *outLayer20Count = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(windowList); i++) {
        CFDictionaryRef info = CFArrayGetValueAtIndex(windowList, i);
        CFStringRef owner = CFDictionaryGetValue(info, kCGWindowOwnerName);
        CFNumberRef layerNumber = CFDictionaryGetValue(info, kCGWindowLayer);
        int layer = 0;
        if (!owner || !CFEqual(owner, CFSTR("Dock")) || !layerNumber ||
            !CFNumberGetValue(layerNumber, kCFNumberIntType, &layer)) {
            continue;
        }
        if (layer == 18) {
            (*outLayer18Count)++;
        } else if (layer == 20) {
            (*outLayer20Count)++;
        }
    }
}

// Both overlays show Dock windows at layers 18 and 20. App Exposé has no more
// layer-20 windows than layer-18 ones; Mission Control has more.
bool iss_is_expose_detected_in_window_list(CFArrayRef windowList) {
    int layer18Count = 0;
    int layer20Count = 0;
    scan_dock_window_list(windowList, &layer18Count, &layer20Count);
    return layer18Count > 0 && layer20Count > 0 && layer20Count <= layer18Count;
}

bool iss_is_mission_control_detected_in_window_list(CFArrayRef windowList) {
    int layer18Count = 0;
    int layer20Count = 0;
    scan_dock_window_list(windowList, &layer18Count, &layer20Count);
    return layer18Count > 0 && layer20Count > layer18Count;
}

static bool onscreen_windows_match(bool (*detect)(CFArrayRef windowList)) {
    if (!overlayDetectionEnabled) {
        return false;
    }
    CFArrayRef windowList = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    if (!windowList) {
        return false;
    }
    bool result = detect(windowList);
    CFRelease(windowList);
    return result;
}

bool iss_is_mission_control_active(void) {
    return onscreen_windows_match(iss_is_mission_control_detected_in_window_list);
}

// Rounds to the smallest non-zero 16.16 fixed-point value: it keeps the direction but
// leaves nothing to animate, and the velocity still commits the switch. Full progress
// switches too, but the previous space flashes before it lands.
static const double kMinimalSwipeProgress = 0.000016;

// The fling on the ended phase is what commits the switch on macOS 27. The payload
// field is 16.16 fixed point, so it must stay under 32767.
static const double kFlingVelocity = 9999.0;
static const double kMaxFlingVelocity = 32767.0;

// Smooth mode lets the Dock play its slide, sped up by a lower fling. A real
// animation never loses FaceTime's call window, so it needs no home-space
// handling. On macOS 27, 15 is the first value that reads as a slide; the
// original app's 40-80 presets look nearly instant. Overridable with
// `defaults write <bundle id> smoothFlingVelocity N`; lower is a slower slide.
static const double kSmoothFlingVelocity = 15.0;
static bool smoothSwitching = false;

// A window that shows on every space (FaceTime's call window) still belongs to
// the space it was created on. Landing on that home space with minimal progress
// leaves it hidden until the next transition, likely because the space's
// surfaces are built as progress advances. Real progress on Changed/Ended fixes
// it at full velocity but flickers slightly, so it's only used for those
// landings. Tested working from 0.1 to 1.0; less progress flickers less. A
// slower fling also worked, but its safe cutoff drifted (166, later 120).
// Overridable with `defaults write <bundle id> floatingWindowProgress N` (0 < N <= 1),
// read on every such switch so changes apply without a relaunch.
static const double kFloatingWindowProgress = 0.25;

// Returns the app preference if it's a positive number, clamped to max, else fallback
static double positive_pref(CFStringRef key, double fallback, double max) {
    CFPropertyListRef value = CFPreferencesCopyAppValue(key, kCFPreferencesCurrentApplication);
    double result = fallback;
    if (value) {
        double configured = 0;
        if (CFGetTypeID(value) == CFNumberGetTypeID() &&
            CFNumberGetValue(value, kCFNumberDoubleType, &configured) && configured > 0) {
            result = configured < max ? configured : max;
        }
        CFRelease(value);
    }
    return result;
}

static bool window_spaces_contain(CFArrayRef spaces, CGSSpaceID space) {
    for (CFIndex i = 0; i < CFArrayGetCount(spaces); i++) {
        CFNumberRef number = CFArrayGetValueAtIndex(spaces, i);
        CGSSpaceID value = 0;
        if (number && CFGetTypeID(number) == CFNumberGetTypeID() &&
            CFNumberGetValue(number, kCFNumberSInt64Type, &value) && value == space) {
            return true;
        }
    }
    return false;
}

static bool dict_double(CFDictionaryRef dict, CFStringRef key, double *out) {
    CFNumberRef number = dict ? CFDictionaryGetValue(dict, key) : NULL;
    return number && CFGetTypeID(number) == CFNumberGetTypeID() &&
           CFNumberGetValue(number, kCFNumberDoubleType, out);
}

// Visible windows below the menu bar level. Menu bar and system overlay layers, invisible
// helpers and tiny windows can't be a call window and shouldn't slow switches.
static bool is_floating_window_candidate(CFDictionaryRef info) {
    double layer = 0, alpha = 0;
    CGRect bounds;
    CFDictionaryRef boundsDict = CFDictionaryGetValue(info, kCGWindowBounds);
    return dict_double(info, kCGWindowLayer, &layer) && layer < kCGMainMenuWindowLevel &&
           dict_double(info, kCGWindowAlpha, &alpha) && alpha > 0 &&
           boundsDict && CGRectMakeWithDictionaryRepresentation(boundsDict, &bounds) &&
           bounds.size.width >= 50 && bounds.size.height >= 50;
}

static CFArrayRef copy_spaces_for_windows(CGSConnectionID connection, const void **ids, CFIndex count) {
    CFArrayRef idArray = CFArrayCreate(NULL, ids, count, &kCFTypeArrayCallBacks);
    if (!idArray) {
        return NULL;
    }
    CFArrayRef spaces = CGSCopySpacesForWindows(connection, kCGSAllSpacesMask, idArray);
    CFRelease(idArray);
    return spaces;
}

// Returns an on-screen window whose home is `target` but that isn't listed on
// `current` (so it shows on every space), or 0.
static CGWindowID floating_window_with_home(CGSSpaceID target, CGSSpaceID current) {
    if (&CGSCopySpacesForWindows == NULL || target == 0) {
        return 0;
    }
    CFArrayRef windows = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!windows) {
        return 0;
    }
    CFIndex windowCount = CFArrayGetCount(windows);
    const void **ids = calloc((size_t)(windowCount > 0 ? windowCount : 1), sizeof(void *));
    CFIndex idCount = 0;
    for (CFIndex i = 0; ids && i < windowCount; i++) {
        CFDictionaryRef info = CFArrayGetValueAtIndex(windows, i);
        CFNumberRef idNumber = CFDictionaryGetValue(info, kCGWindowNumber);
        if (idNumber && is_floating_window_candidate(info)) {
            ids[idCount++] = idNumber;
        }
    }

    CGSConnectionID connection = CGSMainConnectionID();
    CGWindowID found = 0;
    // One call for all candidates; per-window lookups only if one of them lives on the target
    CFArrayRef allSpaces = idCount > 0 ? copy_spaces_for_windows(connection, ids, idCount) : NULL;
    bool targetHasCandidate = allSpaces && window_spaces_contain(allSpaces, target);
    if (allSpaces) {
        CFRelease(allSpaces);
    }
    for (CFIndex i = 0; targetHasCandidate && i < idCount && found == 0; i++) {
        CFArrayRef spaces = copy_spaces_for_windows(connection, &ids[i], 1);
        if (!spaces) {
            continue;
        }
        if (window_spaces_contain(spaces, target) && !window_spaces_contain(spaces, current)) {
            CFNumberGetValue(ids[i], kCFNumberSInt32Type, &found);
        }
        CFRelease(spaces);
    }
    free(ids);
    CFRelease(windows);
    return found;
}

// Cached natural scrolling preference; -1 means re-read it
static int naturalScrolling = -1;

static const CFStringRef kSwipeScrollDirectionChanged = CFSTR("SwipeScrollDirectionDidChangeNotification");

// Posted by System Settings when the natural scrolling checkbox is toggled
static void natural_scrolling_changed(CFNotificationCenterRef center, void *observer,
                                      CFNotificationName name, const void *object,
                                      CFDictionaryRef userInfo) {
    (void)center;
    (void)observer;
    (void)name;
    (void)object;
    (void)userInfo;
    CFPreferencesAppSynchronize(kCFPreferencesAnyApplication);
    naturalScrolling = -1;
}

// On macOS 27 right is negative, and the Dock reads the posted sign through the
// natural scrolling preference, so it flips again with natural scrolling off.
static double swipe_sign(ISSDirection direction) {
    if (naturalScrolling < 0) {
        Boolean valid = false;
        Boolean natural = CFPreferencesGetAppBooleanValue(CFSTR("com.apple.swipescrolldirection"),
                                                          kCFPreferencesAnyApplication, &valid);
        naturalScrolling = (!valid || natural) ? 1 : 0;
    }
    const double sign = (direction == ISSDirectionRight) ? -1.0 : 1.0;
    return naturalScrolling ? sign : -sign;
}

static CGEventRef create_dock_swipe_event(CGSGesturePhase phase) {
    CGEventRef event = CGEventCreate(NULL);
    if (!event) {
        return NULL;
    }
    CGEventSetIntegerValueField(event, kCGSEventTypeField, kCGSEventDockControl);
    CGEventSetIntegerValueField(event, kCGEventGestureHIDType, kIOHIDEventTypeDockSwipe);
    CGEventSetIntegerValueField(event, kCGEventGesturePhase, phase);
    CGEventSetIntegerValueField(event, kCGEventGestureSwipeMotion, kCGGestureMotionHorizontal);
    return event;
}

static bool post_dock_swipe(CGSGesturePhase phase, ISSDirection direction, double progress, double velocity) {
    const double sign = swipe_sign(direction);

    CGEventRef event = create_dock_swipe_event(phase);
    if (!event) {
        return false;
    }
    CGEventSetDoubleValueField(event, kCGEventGestureSwipeProgress, sign * progress);
    // Fields a real trackpad swipe carries (from FasterSwiper's traces).
    CGEventSetIntegerValueField(event, kCGEventGesturePhaseAlias, phase);
    CGEventSetDoubleValueField(event, kCGEventGestureZoomDeltaY, 3.0);
    CGEventSetDoubleValueField(event, kCGEventGestureSwipeMachTimestamp, (double)mach_absolute_time());
    CGEventSetDoubleValueField(event, kCGEventGestureSwipePositionX, 0.1);
    // Set before augmenting, which rebuilds the event from its serialized fields
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, kSyntheticEventTag);
    // Match FasterSwiper: only the Ended event carries velocity.
    if (phase == kCGSGesturePhaseEnded) {
        CGEventSetDoubleValueField(event, kCGEventGestureSwipeVelocityX, sign * velocity);
    }

    CGEventRef augmented = iss_create_augmented_dock_swipe_event(event);
    CFRelease(event);
    if (!augmented) {
        return false;
    }

    // The Dock ignores a DockControl event without a companion gesture event
    CGEventRef companion = CGEventCreate(NULL);
    if (!companion) {
        CFRelease(augmented);
        return false;
    }
    CGEventSetIntegerValueField(companion, kCGSEventTypeField, kCGSEventGesture);
    CGEventSetIntegerValueField(companion, kCGEventSourceUserData, kSyntheticEventTag);
    CGEventPost(kCGSessionEventTap, augmented);
    CGEventPost(kCGSessionEventTap, companion);
    CFRelease(augmented);
    CFRelease(companion);
    return true;
}

// Began always carries minimal progress so no intermediate frame is drawn;
// `progress` applies to Changed and Ended. All phases go out back to back:
// holding Ended back (tried 16-33ms with progress 0.01-0.05) made FaceTime's
// call window flicker continuously.
static bool perform_switch_gesture(ISSDirection direction, double progress, double velocity) {
    // All three phases are needed; with only two, Mission Control doesn't work.
    return post_dock_swipe(kCGSGesturePhaseBegan,   direction, kMinimalSwipeProgress, velocity)
        && post_dock_swipe(kCGSGesturePhaseChanged, direction, progress, velocity)
        && post_dock_swipe(kCGSGesturePhaseEnded,   direction, progress, velocity);
}

static bool is_at_edge(const ISSSpaceInfo *info, ISSDirection direction) {
    return direction == ISSDirectionLeft ? info->currentIndex == 0 : info->currentIndex + 1 >= info->spaceCount;
}

bool iss_switch(ISSDirection direction) {
    const char *name = direction == ISSDirectionLeft ? "left" : "right";

    if (pendingSwitchTime != 0) {
        CFTimeInterval waited = CFAbsoluteTimeGetCurrent() - pendingSwitchTime;
        if (waited < kPendingSwitchTimeout) {
            os_log_debug(swipeLog, "switch %{public}s: busy, previous switch unconfirmed for %.0fms",
                         name, waited * 1000.0);
            return false;
        }
        os_log_debug(swipeLog, "switch %{public}s: previous switch was dropped", name);
        pendingSwitchTime = 0;
    }

    ISSSpaceInfo info;
    if (!load_space_info(&info)) {
        os_log_error(swipeLog, "switch %{public}s: no space info", name);
        return false;
    }
    if (is_at_edge(&info, direction)) {
        os_log_debug(swipeLog, "switch %{public}s: at edge (cgs=%u count=%u)", name, info.currentIndex, info.spaceCount);
        return false;
    }

    unsigned int target = direction == ISSDirectionLeft ? info.currentIndex - 1 : info.currentIndex + 1;
    CGSSpaceID targetSpace = direction == ISSDirectionLeft ? info.leftSpace : info.rightSpace;
    double progress = kMinimalSwipeProgress;
    double velocity = kFlingVelocity;
    CGWindowID floatingWindow = 0;
    if (smoothSwitching) {
        CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
        velocity = positive_pref(CFSTR("smoothFlingVelocity"), kSmoothFlingVelocity, kMaxFlingVelocity);
    } else {
        floatingWindow = floating_window_with_home(targetSpace, info.currentSpace);
        if (floatingWindow) {
            CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
            progress = positive_pref(CFSTR("floatingWindowProgress"), kFloatingWindowProgress, 1.0);
        }
    }
    os_log_debug(swipeLog, "switch %{public}s: mode=%{public}s cgs=%u target=%u count=%u velocity=%.0f "
                 "progress=%f floatingWindow=%u",
                 name, smoothSwitching ? "smooth" : "instant", info.currentIndex, target, info.spaceCount,
                 velocity, progress, floatingWindow);
    if (switchWillPostCallback) {
        switchWillPostCallback();
    }
    if (!perform_switch_gesture(direction, progress, velocity)) {
        os_log_error(swipeLog, "switch %{public}s: posting the swipe failed", name);
        return false;
    }
    pendingSwitchTime = CFAbsoluteTimeGetCurrent();
    return true;
}

static void reset_swipe_state(void) {
    swipeTracking = false;
    swipeFired = false;
}

static bool is_gesture_event(CGSEventType eventType) {
    return eventType == kCGSEventDockControl || eventType == kCGSEventGesture;
}

// A physical swipe's sign ignores natural scrolling; only the posted swipe is flipped (see swipe_sign)
static void fire_once(double value) {
    if (swipeFired || value == 0.0) {
        return;
    }
    swipeFired = true;
    iss_switch(value > 0.0 ? ISSDirectionRight : ISSDirectionLeft);
}

static CGEventRef handle_dock_swipe(CGEventRef event) {
    uint32_t hidType = (uint32_t)CGEventGetIntegerValueField(event, kCGEventGestureHIDType);
    uint16_t motion = (uint16_t)CGEventGetIntegerValueField(event, kCGEventGestureSwipeMotion);
    if (hidType != kIOHIDEventTypeDockSwipe || motion != kCGGestureMotionHorizontal) {
        return event;
    }
    lastSwipeEventTime = CFAbsoluteTimeGetCurrent();

    switch ((CGSGesturePhase)CGEventGetIntegerValueField(event, kCGEventGesturePhase)) {
    case kCGSGesturePhaseBegan:
        if (onscreen_windows_match(iss_is_expose_detected_in_window_list)) {
            os_log_debug(swipeLog, "began: App Expose detected, passing swipe through");
            // A stuck state from a missed ended event would otherwise swallow this swipe
            reset_swipe_state();
            return event;
        }
        swipeTracking = true;
        swipeFired = false;
        return NULL;

    case kCGSGesturePhaseChanged:
        if (!swipeTracking) {
            return event;
        }
        fire_once(CGEventGetDoubleValueField(event, kCGEventGestureSwipeProgress));
        return NULL;

    case kCGSGesturePhaseEnded:
        if (!swipeTracking) {
            return event;
        }
        fire_once(CGEventGetDoubleValueField(event, kCGEventGestureSwipeVelocityX));
        reset_swipe_state();
        // On macOS 27 the Dock needs the real ended event to close its gesture
        // state; zero the motion so it doesn't switch a second time
        CGEventSetDoubleValueField(event, kCGEventGestureSwipeProgress, 0.0);
        CGEventSetDoubleValueField(event, kCGEventGestureSwipeVelocityX, 0.0);
        CGEventSetDoubleValueField(event, kCGEventGestureSwipeVelocityY, 0.0);
        return event;

    case kCGSGesturePhaseCancelled:
        if (!swipeTracking) {
            return event;
        }
        reset_swipe_state();
        return NULL;

    default:
        return swipeTracking ? NULL : event;
    }
}

static CGEventRef event_tap_callback(CGEventTapProxy proxy, CGEventType type,
                                     CGEventRef event, void *refcon) {
    (void)proxy;
    (void)refcon;

    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        CGEventTapEnable(globalTap, true);
        // Keep a swipe that's still going, so the rest of it (including the real ended
        // event, which would switch again) stays neutralized. If its ended event slipped
        // past while disabled, the next Began resets the state and the stale check
        // below frees companion events.
        if (CFAbsoluteTimeGetCurrent() - lastSwipeEventTime > kStaleSwipeTimeout) {
            reset_swipe_state();
        }
        return event;
    }

    if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == kSyntheticEventTag) {
        return event;
    }

    CGSEventType eventType = (CGSEventType)CGEventGetIntegerValueField(event, kCGSEventTypeField);
    if (!swipeOverrideEnabled || !is_gesture_event(eventType)) {
        return event;
    }

    // Real trackpad gestures come from the HID system (sourcePid 0)
    pid_t sourcePid = (pid_t)CGEventGetIntegerValueField(event, kCGEventSourceUnixProcessID);
    if (sourcePid != 0) {
        return event;
    }

    if (eventType == kCGSEventDockControl) {
        return handle_dock_swipe(event);
    }

    // Keep tracking so a late ended event is still neutralized; the next Began resets it
    bool stale = CFAbsoluteTimeGetCurrent() - lastSwipeEventTime > kStaleSwipeTimeout;
    return swipeTracking && !stale ? NULL : event;
}

bool iss_init(void) {
    if (globalTap) {
        return true;
    }

    if (!swipeLog) {
        swipeLog = os_log_create("com.interversehq.InstantSpaceSwitcher", "swipe");
    }

    CGEventMask mask = CGEventMaskBit(kCGSEventGesture) | CGEventMaskBit(kCGSEventDockControl);
    globalTap = CGEventTapCreate(
        kCGSessionEventTap,
        kCGHeadInsertEventTap,
        kCGEventTapOptionDefault,
        mask,
        event_tap_callback,
        NULL
    );
    if (!globalTap) {
        static bool loggedFailure = false;
        if (!loggedFailure) {
            os_log_error(swipeLog, "CGEventTapCreate failed (trusted=%d); retrying every second",
                         AXIsProcessTrusted());
            loggedFailure = true;
        }
        return false;
    }

    CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(NULL, globalTap, 0);
    if (!source) {
        CFRelease(globalTap);
        globalTap = NULL;
        return false;
    }
    CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
    CFRelease(source);
    CGEventTapEnable(globalTap, true);

    naturalScrolling = -1;
    CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(),
                                    &naturalScrolling, natural_scrolling_changed,
                                    kSwipeScrollDirectionChanged,
                                    NULL, CFNotificationSuspensionBehaviorDeliverImmediately);
    return true;
}

void iss_set_swipe_override(bool enabled) {
    swipeOverrideEnabled = enabled;
    if (!enabled) {
        reset_swipe_state();
    }
}

void iss_set_smooth_switching(bool enabled) {
    smoothSwitching = enabled;
}

void iss_set_overlay_detection_enabled(bool enabled) {
    overlayDetectionEnabled = enabled;
}

void iss_space_did_change(void) {
    ISSSpaceInfo info;
    bool loaded = load_space_info(&info);
    bool confirmsSwitch = pendingSwitchTime != 0;
    os_log_debug(swipeLog, "space changed: cgs=%d %{public}s", loaded ? (int)info.currentIndex : -1,
                 confirmsSwitch ? "confirms switch" : "external");
    pendingSwitchTime = 0;

    if (confirmsSwitch && loaded && switchCallback) {
        switchCallback(info.currentIndex);
    }
}

void iss_set_switch_callback(ISSSwitchCallback callback) {
    switchCallback = callback;
}

void iss_set_switch_will_post_callback(ISSSwitchWillPostCallback callback) {
    switchWillPostCallback = callback;
}
