import Carbon
@testable import InstantSpaceSwitcher
import XCTest

@MainActor
final class HotkeyCombinationTests: XCTestCase {
  private func shortcut(_ modifiers: Int, key: Int = kVK_ANSI_1) -> HotkeyCombination {
    HotkeyCombination(keyCode: UInt32(key), modifiers: UInt32(modifiers))
  }

  func testOptionOnlyShortcutsAreInvalid() {
    XCTAssertFalse(shortcut(optionKey).isValid)
    XCTAssertFalse(shortcut(optionKey | shiftKey).isValid)
    XCTAssertTrue(shortcut(optionKey | controlKey).isValid)
  }

  func testBareFunctionKeyIsValid() {
    XCTAssertTrue(shortcut(0, key: kVK_F5).isValid)
    XCTAssertTrue(shortcut(0, key: kVK_F13).isValid)
    XCTAssertTrue(shortcut(0, key: kVK_F20).isValid)
    XCTAssertFalse(shortcut(0).isValid)
  }

  func testCommonAppShortcutDetection() {
    XCTAssertTrue(shortcut(cmdKey, key: kVK_ANSI_W).isCommonAppShortcut)
    XCTAssertTrue(shortcut(cmdKey | shiftKey, key: kVK_ANSI_T).isCommonAppShortcut)
    XCTAssertFalse(HotkeyCombination.defaultLeft.isCommonAppShortcut)
    XCTAssertFalse(shortcut(cmdKey | optionKey).isCommonAppShortcut)
    XCTAssertFalse(shortcut(controlKey).isCommonAppShortcut)
  }

  func testDisplayString() {
    XCTAssertEqual(HotkeyCombination.defaultLeft.displayString, "⌃⌥⌘←")
  }

  func testKeypadKeysLookDifferentFromMainRow() {
    XCTAssertNotEqual(shortcut(cmdKey, key: kVK_ANSI_Keypad1).keyLabel, shortcut(cmdKey).keyLabel)
  }

  func testSystemShortcutsIgnoreTheFnFlag() {
    // How macOS reports ⌃← ("Move left a space")
    let system = HotkeyCombination.systemShortcut(keyCode: kVK_LeftArrow, modifiers: 0x21000)
    XCTAssertEqual(system, shortcut(controlKey, key: kVK_LeftArrow))
  }

  func testShortcutSavedByOlderVersionsStillDecodes() throws {
    let json = """
      {
        "keyCode": \(kVK_ANSI_1),
        "modifiers": \(cmdKey),
        "displayKey": "1",
        "keyEquivalent": "1",
        "optionKeyKind": "right"
      }
      """

    let decoded = try JSONDecoder().decode(HotkeyCombination.self, from: Data(json.utf8))

    XCTAssertEqual(decoded, shortcut(cmdKey))
  }
}
