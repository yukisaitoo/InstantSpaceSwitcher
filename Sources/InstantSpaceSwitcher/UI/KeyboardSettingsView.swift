import SwiftUI

struct KeyboardSettingsView: View {
  /// A recorded shortcut that's saved only if the user confirms the warning
  private struct PendingShortcut {
    let combination: HotkeyCombination
    let identifier: HotkeyIdentifier
    let title: String
    let message: String
  }

  @ObservedObject private var store = HotkeyStore.shared
  @ObservedObject private var manager = HotkeyManager.shared

  /// The other shortcut that already uses the recorded keys
  @State private var conflict: HotkeyIdentifier?
  @State private var pending: PendingShortcut?
  @State private var failed: (identifier: HotkeyIdentifier, issue: HotkeyManager.Issue)?

  var body: some View {
    Form {
      Section {
        ForEach(HotkeyIdentifier.allCases, id: \.self, content: row)
      } footer: {
        HStack {
          Spacer()
          Button("Reset All to Defaults", action: store.resetToDefaults)
        }
      }
    }
    .formStyle(.grouped)
    .scrollDisabled(true)
    .frame(width: 500)
    .fixedSize(horizontal: false, vertical: true)
    .alert("Shortcut already in use", isPresented: Binding(isPresent: $conflict), presenting: conflict) { _ in
    } message: { other in
      Text("This shortcut is already assigned to \(other.displayName).")
    }
    .alert(pending?.title ?? "", isPresented: Binding(isPresent: $pending), presenting: pending) { pending in
      Button("Use Anyway") { store.update(pending.combination, for: pending.identifier) }
      Button("Cancel", role: .cancel) {}
    } message: { pending in
      Text(pending.message)
    }
    .alert(
      failed.map { "\($0.identifier.displayName): \($0.issue.message)" } ?? "",
      isPresented: Binding(isPresent: $failed)
    ) {}
    // Only problems that appear while Settings is open, i.e. caused by a change made here
    .onChange(of: manager.issues) { old, new in
      if let (identifier, failure) = new.first(where: { old[$0.key] != $0.value }) {
        failed = (identifier, failure.issue)
      }
    }
  }

  private func row(_ identifier: HotkeyIdentifier) -> some View {
    HStack {
      Toggle(
        identifier.displayName,
        isOn: Binding(get: { store.isEnabled(identifier) }, set: { store.setEnabled($0, for: identifier) })
      )
      .toggleStyle(.checkbox)
      .labelsHidden()
      Text(identifier.displayName)
        .foregroundStyle(store.isEnabled(identifier) ? .primary : .secondary)
      Spacer()
      ShortcutRecorder(
        title: identifier.displayName,
        combination: store.combination(for: identifier),
        isEnabled: store.isEnabled(identifier)
      ) { record($0, for: identifier) }
      .fixedSize()
    }
  }

  private func record(_ combination: HotkeyCombination, for identifier: HotkeyIdentifier) {
    let isNew = combination != store.combination(for: identifier)
    if let other = HotkeyIdentifier.allCases.first(where: { $0 != identifier && store.combination(for: $0) == combination }) {
      conflict = other
    } else if isNew, combination.isTakenBySystem {
      pending = PendingShortcut(
        combination: combination, identifier: identifier,
        title: "macOS already uses this shortcut",
        message: "It's turned on in System Settings › Keyboard › Keyboard Shortcuts.")
    } else if isNew, combination.isCommonAppShortcut {
      pending = PendingShortcut(
        combination: combination, identifier: identifier,
        title: "Apps use this shortcut",
        message: "\(combination.displayString) is likely a command in many apps. Using it here takes it away from all of them.")
    } else {
      store.update(combination, for: identifier)
    }
  }
}
