import ISS
import XCTest

// Tests how ISS.c finds the active space in one CGSCopyManagedDisplaySpaces entry,
// which decides whether a switch is posted at all.

final class SpacePositionTests: XCTestCase {
  private func space(_ id: UInt64) -> NSDictionary {
    ["id64": NSNumber(value: id)]
  }

  private func display(_ spaces: [Any], current: UInt64? = nil) -> NSDictionary {
    var dict: [String: Any] = ["Spaces": spaces]
    if let current {
      dict["Current Space"] = space(current)
    }
    return dict as NSDictionary
  }

  private func position(
    _ display: NSDictionary, global: UInt64 = 0
  ) -> (index: UInt32, count: UInt32)? {
    var index: UInt32 = 0
    var count: UInt32 = 0
    guard iss_space_position_in_display(display as CFDictionary, global, &index, &count) else {
      return nil
    }
    return (index, count)
  }

  private func assertPosition(
    _ display: NSDictionary, global: UInt64 = 0, index: UInt32, count: UInt32,
    file: StaticString = #filePath, line: UInt = #line
  ) {
    guard let result = position(display, global: global) else {
      return XCTFail("no position found", file: file, line: line)
    }
    XCTAssertEqual(result.index, index, "index", file: file, line: line)
    XCTAssertEqual(result.count, count, "count", file: file, line: line)
  }

  private var threeSpaces: [Any] { [space(10), space(20), space(30)] }

  func testFirstMiddleAndLastSpace() {
    assertPosition(display(threeSpaces, current: 10), index: 0, count: 3)
    assertPosition(display(threeSpaces, current: 20), index: 1, count: 3)
    assertPosition(display(threeSpaces, current: 30), index: 2, count: 3)
  }

  func testSingleSpace() {
    assertPosition(display([space(10)], current: 10), index: 0, count: 1)
  }

  func testMissingCurrentSpaceFallsBackToGlobal() {
    assertPosition(display(threeSpaces), global: 20, index: 1, count: 3)
  }

  func testZeroCurrentSpaceFallsBackToGlobal() {
    assertPosition(display(threeSpaces, current: 0), global: 30, index: 2, count: 3)
  }

  func testDisplayCurrentSpaceWinsOverGlobal() {
    assertPosition(display(threeSpaces, current: 10), global: 30, index: 0, count: 3)
  }

  func testMalformedEntriesAreSkipped() {
    let spaces: [Any] = [space(10), "not a space", NSDictionary(), space(20)]
    assertPosition(display(spaces, current: 20), index: 1, count: 2)
  }

  func testActiveSpaceNotOnThisDisplayIsNotFound() {
    XCTAssertNil(position(display(threeSpaces, current: 99)))
    XCTAssertNil(position(display(threeSpaces), global: 0))
  }

  func testMissingSpacesArrayIsNotFound() {
    XCTAssertNil(position(NSDictionary(), global: 10))
  }
}
