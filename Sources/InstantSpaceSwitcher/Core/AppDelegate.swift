import AppKit
import Combine
import ISS

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
  private let hotkeyStore = HotkeyStore.shared
  private lazy var preferencesWindowController = PreferencesWindowController()
  private lazy var menuBarController = MenuBarController(
    openSettings: { [weak self] in self?.preferencesWindowController.present() },
    openAbout: { [weak self] in self?.openAbout(nil) }
  )
  private var cancellables = Set<AnyCancellable>()

  func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
    preferencesWindowController.present()
    return false
  }

  func applicationDidFinishLaunching(_ notification: Notification) {
    ensureAccessibilityPermission()

    if !iss_init() {
      scheduleIssInitRetry()
    }

    iss_set_swipe_override(Settings.swipeOverride)
    iss_set_smooth_switching(Settings.smoothSwitching)
    iss_set_overlay_detection_enabled(Settings.overlayDetectionEnabled)

    // Both run on the main thread: before a switch is posted, and from iss_space_did_change below
    iss_set_switch_will_post_callback {
      MainActor.assumeIsolated { OSDWindow.shared.switchWillStart() }
    }
    iss_set_switch_callback { newSpaceIndex in
      DispatchQueue.main.async {
        MainActor.assumeIsolated { OSDWindow.shared.show(message: "\(Int(newSpaceIndex) + 1)") }
      }
    }

    setupMainMenu()
    bindMenuBarIcon()
    bindHotkeys()
    NSWorkspace.shared.notificationCenter.addObserver(
      forName: NSWorkspace.activeSpaceDidChangeNotification, object: nil, queue: .main
    ) { _ in
      iss_space_did_change()
    }

    OSDWindow.shared.prewarm()
  }

  private func scheduleIssInitRetry() {
    DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) { [weak self] in
      if !iss_init() {
        self?.scheduleIssInitRetry()
      }
    }
  }

  /// Prompts only if the app isn't trusted yet
  private func ensureAccessibilityPermission() {
    let promptKey = kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String
    let options = [promptKey: true] as CFDictionary
    _ = AXIsProcessTrustedWithOptions(options)
  }

  private func setupMainMenu() {
    let appMenu = NSMenu(title: Constants.appName)
    appMenu.addItem(NSMenuItem(title: "About", action: #selector(openAbout), target: self, symbolName: "info.circle"))
    appMenu.addItem(.separator())
    appMenu.addItem(
      NSMenuItem(
        title: "Settings…", action: #selector(openPreferences), keyEquivalent: ",", target: self,
        symbolName: "gearshape"))
    appMenu.addItem(.separator())

    let servicesItem = NSMenuItem(title: "Services", action: nil)
    servicesItem.submenu = NSMenu()
    NSApp.servicesMenu = servicesItem.submenu
    appMenu.addItem(servicesItem)
    appMenu.addItem(.separator())

    appMenu.addItem(
      NSMenuItem(
        title: "Hide \(Constants.appName)", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h",
        target: NSApp))
    let hideOthersItem = NSMenuItem(
      title: "Hide Others", action: #selector(NSApplication.hideOtherApplications(_:)), keyEquivalent: "h",
      target: NSApp)
    hideOthersItem.keyEquivalentModifierMask = [.command, .option]
    appMenu.addItem(hideOthersItem)
    appMenu.addItem(
      NSMenuItem(title: "Show All", action: #selector(NSApplication.unhideAllApplications(_:)), target: NSApp))
    appMenu.addItem(.separator())
    appMenu.addItem(
      NSMenuItem(title: "Quit", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q", target: NSApp))

    let fileMenu = NSMenu(title: "File")
    fileMenu.addItem(
      NSMenuItem(title: "Close Window", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w"))

    let mainMenu = NSMenu()
    for submenu in [appMenu, fileMenu] {
      let item = NSMenuItem()
      item.submenu = submenu
      mainMenu.addItem(item)
    }
    NSApp.mainMenu = mainMenu
  }

  @objc private func openPreferences(_ sender: Any?) {
    preferencesWindowController.present()
  }

  @objc private func openAbout(_ sender: Any?) {
    NSApp.activate()

    var options: [NSApplication.AboutPanelOptionKey: Any] = [:]
    if let gitHash = Bundle.main.object(forInfoDictionaryKey: "GitCommitHash") as? String {
      options[.version] = gitHash
    }
    NSApp.orderFrontStandardAboutPanel(options: options)
  }

  private func bindMenuBarIcon() {
    UserDefaults.standard.publisher(for: \.showMenuBarIcon)
      .removeDuplicates()
      .receive(on: RunLoop.main)
      .sink { [weak self] visible in self?.menuBarController.isVisible = visible }
      .store(in: &cancellables)
  }

  private func bindHotkeys() {
    hotkeyStore.$hotkeys.combineLatest(hotkeyStore.$enabledStates)
      .receive(on: RunLoop.main)
      .sink { [weak self] _ in self?.reregisterAllHotkeys() }
      .store(in: &cancellables)
  }

  private func reregisterAllHotkeys() {
    for identifier in HotkeyIdentifier.allCases {
      registerHotkey(identifier)
    }
  }

  private func registerHotkey(_ identifier: HotkeyIdentifier) {
    let combination = hotkeyStore.combination(for: identifier)

    // Shortcuts saved by older versions may no longer be valid
    guard hotkeyStore.isEnabled(identifier), combination.isValid else {
      HotkeyManager.shared.unregister(identifier: identifier)
      return
    }

    HotkeyManager.shared.register(identifier: identifier, combination: combination) {
      // Skipped switches stay silent: people tap around to find where they are
      _ = iss_switch(identifier.direction)
    }
  }
}

private extension HotkeyIdentifier {
  var direction: ISSDirection {
    switch self {
    case .left: return ISSDirectionLeft
    case .right: return ISSDirectionRight
    }
  }
}
