import Carbon
@testable import InstantSpaceSwitcher
import XCTest

final class HotkeyStoreTests: XCTestCase {
  private func shortcut(_ modifiers: Int, key: Int = kVK_ANSI_1) -> HotkeyCombination {
    HotkeyCombination(keyCode: UInt32(key), modifiers: UInt32(modifiers))
  }

  func testHotkeyCanBeSavedAndLoaded() {
    withTemporaryDefaults { defaults in
      let combination = shortcut(cmdKey, key: kVK_ANSI_A)
      HotkeyStore(defaults: defaults).update(combination, for: .right)

      XCTAssertEqual(HotkeyStore(defaults: defaults).combination(for: .right), combination)
    }
  }

  func testResetRemovesOverrides() {
    withTemporaryDefaults { defaults in
      let store = HotkeyStore(defaults: defaults)
      store.update(shortcut(cmdKey), for: .left)
      store.setEnabled(false, for: .right)

      store.resetToDefaults()

      XCTAssertEqual(store.combination(for: .left), .defaultLeft)
      XCTAssertTrue(store.isEnabled(.right))
      // Removed rather than overwritten with the defaults
      XCTAssertTrue(defaults.persistentDomain(forName: suiteName)?.isEmpty ?? true)
    }
  }

  // Stable per test, so a run leaves at most one empty plist per test behind instead of piling up
  private var suiteName: String { "HotkeyStoreTests.\(name)" }

  private func withTemporaryDefaults(_ body: (UserDefaults) -> Void) {
    let defaults = UserDefaults(suiteName: suiteName)!
    defaults.removePersistentDomain(forName: suiteName)
    defer { defaults.removePersistentDomain(forName: suiteName) }
    body(defaults)
  }
}
