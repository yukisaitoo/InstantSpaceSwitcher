#ifndef ISS_H
#define ISS_H

#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>

bool iss_init(void);

typedef enum {
    ISSDirectionLeft = 0,
    ISSDirectionRight = 1
} ISSDirection;

// Returns true if a switch was posted and awaits confirmation. Returns false if the move is out
// of bounds, the previous switch is unconfirmed, space info is unavailable, or posting failed
// (which may leave a partly posted gesture).
bool iss_switch(ISSDirection direction);

// Replaces native horizontal Dock swipes with instant switches.
void iss_set_swipe_override(bool enabled);

// When enabled, switches play a fast Dock slide instead of jumping instantly.
void iss_set_smooth_switching(bool enabled);

// Called once each switch is confirmed, on the thread that calls iss_space_did_change;
// newSpaceIndex is zero-based. Pass NULL to clear.
typedef void (*ISSSwitchCallback)(unsigned int newSpaceIndex);
void iss_set_switch_callback(ISSSwitchCallback callback);

// Called on the main thread just before a switch is posted. Pass NULL to clear.
typedef void (*ISSSwitchWillPostCallback)(void);
void iss_set_switch_will_post_callback(ISSSwitchWillPostCallback callback);

// Call from activeSpaceDidChangeNotification to confirm the in-flight switch.
void iss_space_did_change(void);

// When disabled, iss_is_mission_control_active and the Exposé check always report inactive.
void iss_set_overlay_detection_enabled(bool enabled);
bool iss_is_mission_control_active(void);

// Classify a CGWindowListCopyWindowInfo result. Public so tests can feed fixtures.
bool iss_is_expose_detected_in_window_list(CFArrayRef windowList);
bool iss_is_mission_control_detected_in_window_list(CFArrayRef windowList);

// Find the active space in one CGSCopyManagedDisplaySpaces entry, falling back to
// globalActiveSpace when the display has no current space. Public so tests can feed fixtures.
bool iss_space_position_in_display(CFDictionaryRef display, uint64_t globalActiveSpace,
                                   unsigned int *outIndex, unsigned int *outCount);

#endif /* ISS_H */
