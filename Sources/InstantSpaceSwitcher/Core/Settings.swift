import Foundation

/// Read-only access for code outside the settings views, which write through @AppStorage.
enum Settings {
  enum Key {
    static let swipeOverride = "swipeOverride"
    static let smoothSwitching = "smoothSwitching"
    static let overlayDetectionEnabled = "overlayDetectionEnabled"
    static let showOSD = "showOSD"
    static let osdDurationMs = "osdDurationMs"
    static let showOSDInMissionControl = "showOSDInMissionControl"
    static let showMenuBarIcon = "showMenuBarIcon"
  }

  static let defaultOverlayDetectionEnabled = true
  static let defaultShowMenuBarIcon = true
  static let defaultOSDDurationMs = 500

  private static var defaults: UserDefaults { .standard }

  static var swipeOverride: Bool { defaults.bool(forKey: Key.swipeOverride) }

  static var smoothSwitching: Bool { defaults.bool(forKey: Key.smoothSwitching) }

  static var overlayDetectionEnabled: Bool {
    defaults.object(forKey: Key.overlayDetectionEnabled) as? Bool ?? defaultOverlayDetectionEnabled
  }

  static var showOSD: Bool { defaults.bool(forKey: Key.showOSD) }

  static var osdDurationMs: Int { defaults.object(forKey: Key.osdDurationMs) as? Int ?? defaultOSDDurationMs }

  static var showOSDInMissionControl: Bool { defaults.bool(forKey: Key.showOSDInMissionControl) }

  static var showMenuBarIcon: Bool { defaults.showMenuBarIcon }
}

extension UserDefaults {
  /// Named after Settings.Key.showMenuBarIcon, so key-value observing sees @AppStorage writes.
  @objc dynamic var showMenuBarIcon: Bool {
    object(forKey: Settings.Key.showMenuBarIcon) as? Bool ?? Settings.defaultShowMenuBarIcon
  }
}
