import AppKit

@objc(ClashyDockTile)
@MainActor
final class ClashyDockTile: NSObject, @MainActor NSDockTilePlugIn {
    // The main bundle belongs to the Dock host. Load artwork from the enclosing app.
    private let app = Bundle(url: Bundle(for: ClashyDockTile.self).bundleURL
        .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent())
    private lazy var defaults = app?.bundleIdentifier.flatMap { UserDefaults(suiteName: $0) }
    private var observation: NSKeyValueObservation?
    private var tile: NSDockTile?

    func setDockTile(_ dockTile: NSDockTile?) {
        observation = nil
        tile = dockTile
        guard dockTile != nil else { return }
        observation = defaults?.observe(\.clashy_dock_icon) { [weak self] _, _ in
            DispatchQueue.main.async { self?.update_icon() }
        }
        update_icon()
    }

    private func update_icon() {
        guard let tile else { return }
        let icon = defaults?.clashy_dock_icon.flatMap(AppIcon.init(rawValue:)) ?? .default
        if icon != .default, let image = app?.image(forResource: icon.title) {
            let view = NSImageView(frame: NSRect(origin: .zero, size: tile.size))
            view.image = image
            view.autoresizingMask = [.width, .height]
            view.imageScaling = .scaleProportionallyUpOrDown
            tile.contentView = view
        } else {
            tile.contentView = nil
        }
        tile.display()
    }
}
