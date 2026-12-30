import AppKit
import SwiftUI

extension Color {
    static let workspace_background = Color(nsColor: .windowBackgroundColor)
}

extension AppIcon {
    @MainActor var image: NSImage {
        switch self {
        case .scout: NSImage(named: "AppIcon") ?? NSApp.applicationIconImage
        case .summit: NSImage(resource: .summit)
        case .swift: NSImage(resource: .swift)
        case .relay: NSImage(resource: .relay)
        }
    }

    @MainActor func thumbnail(size: CGFloat) -> NSImage {
        // Downsample alternate icons at the display scale from their full-size representations.
        let source = image
        return NSImage(size: NSSize(width: size, height: size), flipped: false) { rect in
            NSGraphicsContext.current?.imageInterpolation = .high
            source.draw(in: rect)
            return true
        }
    }
}

struct BrandMark: View {
    let icon: AppIcon
    let size: CGFloat

    var body: some View {
        Image(nsImage: icon.thumbnail(size: (size * 1.2).rounded()))
            .frame(width: size, height: size)
            .accessibilityHidden(true)
    }
}

struct PageControls<Content: View>: View {
    @ViewBuilder var content: Content

    var body: some View {
        HStack(spacing: 12) { content }
            .frame(maxWidth: .infinity, alignment: .trailing)
            .padding(.horizontal, 28)
            .padding(.vertical, 14)
    }
}

struct StatusPill: View {
    let title: String
    var color = Color.secondary

    var body: some View {
        HStack(spacing: 6) {
            Circle().fill(color).frame(width: 6, height: 6)
            Text(title).font(.caption.weight(.medium))
        }
        .padding(.horizontal, 9)
        .padding(.vertical, 5)
        .background(color.opacity(0.11), in: Capsule())
        .foregroundStyle(color)
        .accessibilityElement(children: .combine)
    }
}

struct Surface<Content: View>: View {
    var padding: CGFloat = 18
    @ViewBuilder var content: Content

    var body: some View {
        content
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(padding)
            .background(.background, in: RoundedRectangle(cornerRadius: 15))
            .overlay {
                RoundedRectangle(cornerRadius: 15).strokeBorder(.primary.opacity(0.08))
            }
    }
}

struct EmptyPage: View {
    let title: String
    let icon: String
    let message: String

    var body: some View {
        ContentUnavailableView(title, systemImage: icon, description: Text(message))
            .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

struct FilterField: View {
    var title: String
    @Binding var text: String
    var width: CGFloat = 184

    var body: some View {
        HStack(spacing: 6) {
            Image(systemName: "magnifyingglass").foregroundStyle(.tertiary)
            TextField(title, text: $text)
                .textFieldStyle(.plain)
            if !text.isEmpty {
                Button { text = "" } label: { Image(systemName: "xmark.circle.fill").foregroundStyle(.tertiary) }
                    .buttonStyle(.plain)
                    .accessibilityLabel("Clear search")
            }
        }
        .padding(7)
        .padding(.horizontal, 3)
        .frame(width: width)
        .background(.primary.opacity(0.055), in: RoundedRectangle(cornerRadius: 7))
    }
}

func byte_count(_ bytes: Int64) -> String {
    bytes.formatted(.byteCount(style: .memory, allowedUnits: .all, spellsOutZero: false))
}
