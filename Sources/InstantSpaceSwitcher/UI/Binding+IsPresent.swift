import SwiftUI

extension Binding where Value == Bool {
  /// True while `item` has a value; setting false clears it. For alerts driven by an optional.
  init<Item>(isPresent item: Binding<Item?>) {
    self.init(get: { item.wrappedValue != nil }, set: { if !$0 { item.wrappedValue = nil } })
  }
}
