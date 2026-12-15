import AppKit
import SwiftUI

extension Color {
    static let workspace_background = Color(nsColor: .windowBackgroundColor)
}

extension AppIcon {
    @MainActor var image: NSImage {
        switch self {
        case .summit: NSImage(named: "AppIcon") ?? NSApp.applicationIconImage
        case .scout: NSImage(resource: .scout)
        case .split: NSImage(resource: .split)
        }
    }
}

struct BrandMark: View {
    let icon: AppIcon
    let size: CGFloat

    private var thumbnail: NSImage {
        // Downsample at the display scale before SwiftUI composites the icon.
        // Scout and Split only have full-size representations.
        let source = icon.image
        let edge = (size * 1.2).rounded()
        return NSImage(size: NSSize(width: edge, height: edge), flipped: false) { rect in
            NSGraphicsContext.current?.imageInterpolation = .high
            source.draw(in: rect)
            return true
        }
    }

    var body: some View {
        Image(nsImage: thumbnail)
            .frame(width: size, height: size)
            .accessibilityHidden(true)
    }
}

struct PageHeading<Actions: View>: View {
    let title: String
    var subtitle: String? = nil
    @ViewBuilder var actions: Actions

    var body: some View {
        HStack(alignment: .center, spacing: 16) {
            VStack(alignment: .leading, spacing: 5) {
                Text(title).font(.system(size: 31, weight: .semibold)).accessibilityAddTraits(.isHeader)
                if let subtitle {
                    Text(subtitle).font(.subheadline).foregroundStyle(.secondary)
                }
            }
            Spacer(minLength: 12)
            actions
        }
        .padding(.horizontal, 28)
        .padding(.top, 24)
        .padding(.bottom, 19)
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
