import AppKit

enum StatusMenuIcon {
    // The three nodes echo the app icon. Cut out the details so the menu bar
    // can tint the entire mark, including when selected or in dark mode.
    static func image(running: Bool, proxy: Bool) -> NSImage {
        let image = NSImage(size: NSSize(width: 24, height: 18), flipped: true) { _ in
            guard let context = NSGraphicsContext.current?.cgContext else { return false }
            context.beginTransparencyLayer(auxiliaryInfo: nil)
            defer { context.endTransparencyLayer() }
            context.setFillColor(CGColor(gray: 0, alpha: 1))
            context.setStrokeColor(CGColor(gray: 0, alpha: 1))
            context.setLineCap(.round)
            context.setLineJoin(.round)

            func dot(_ center: CGPoint, _ radius: CGFloat) {
                context.fillEllipse(in: CGRect(x: center.x - radius, y: center.y - radius,
                                               width: radius * 2, height: radius * 2))
            }

            let left = CGPoint(x: 4, y: 14)
            let top = CGPoint(x: 11.5, y: 3.5)
            let right = CGPoint(x: 19, y: 14)
            context.setLineWidth(running ? 2 : 1.5)
            context.addLines(between: [left, top, right])
            context.strokePath()
            for point in [left, top, right] { dot(point, 3.25) }
            for index in 0..<(proxy ? 2 : 3) {
                dot(CGPoint(x: 8.75 + CGFloat(index) * 2.75, y: 14), 0.9)
            }
            if proxy { dot(CGPoint(x: 18.5, y: 12.5), 5.5) }

            context.setBlendMode(.clear)
            if !running {
                dot(left, 1.85)
                dot(top, 1.85)
                if !proxy { dot(right, 1.85) }
            }
            if proxy {
                context.setLineWidth(1.65)
                if running {
                    context.addLines(between: [CGPoint(x: 15.7, y: 12.5), CGPoint(x: 17.8, y: 14.6),
                                               CGPoint(x: 21.3, y: 10.4)])
                } else {
                    // The core exited while Clashy still has proxy settings to restore.
                    dot(CGPoint(x: 18.5, y: 15.4), 0.95)
                    context.addLines(between: [CGPoint(x: 18.5, y: 9.5), CGPoint(x: 18.5, y: 12.8)])
                }
                context.strokePath()
            }
            return true
        }
        image.isTemplate = true
        return image
    }
}
