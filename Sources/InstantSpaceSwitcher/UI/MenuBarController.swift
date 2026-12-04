import AppKit

/// The optional status item. The app has no Dock icon or visible app menu, so this is
/// the one visible way to reach Settings, About and Quit.
@MainActor
final class MenuBarController: NSObject {
  private let openSettings: () -> Void
  private let openAbout: () -> Void
  private var statusItem: NSStatusItem?

  init(openSettings: @escaping () -> Void, openAbout: @escaping () -> Void) {
    self.openSettings = openSettings
    self.openAbout = openAbout
  }

  /// Hiding removes the item outright, so it holds no menu bar space.
  var isVisible: Bool {
    get { statusItem != nil }
    set {
      if newValue, statusItem == nil {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        item.button?.image = NSImage(
          systemSymbolName: "arrow.left.and.right.square", accessibilityDescription: Constants.appName)
        item.menu = makeMenu()
        statusItem = item
      } else if !newValue, let item = statusItem {
        NSStatusBar.system.removeStatusItem(item)
        statusItem = nil
      }
    }
  }

  private func makeMenu() -> NSMenu {
    let menu = NSMenu()
    menu.addItem(
      NSMenuItem(
        title: "Settings", action: #selector(settingsChosen), target: self,
        symbolName: "gearshape"))
    menu.addItem(
      NSMenuItem(
        title: "About", action: #selector(aboutChosen), target: self,
        symbolName: "info.circle"))
    menu.addItem(.separator())
    menu.addItem(
      NSMenuItem(
        title: "Quit", action: #selector(NSApplication.terminate(_:)), target: NSApp))
    return menu
  }

  @objc private func settingsChosen(_ sender: Any?) {
    openSettings()
  }

  @objc private func aboutChosen(_ sender: Any?) {
    openAbout()
  }
}
