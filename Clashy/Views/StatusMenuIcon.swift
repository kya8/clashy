import AppKit

enum StatusMenuIcon {
    private static let badge = CGPoint(x: 18.25, y: 12)

    static func image(_ icon: AppIcon, running: Bool, proxy: Bool) -> NSImage {
        let image = NSImage(size: NSSize(width: 24, height: 18), flipped: true) { _ in
            guard let context = NSGraphicsContext.current?.cgContext else { return false }
            // Keep the cutouts transparent so the menu bar can tint the whole mark.
            context.beginTransparencyLayer(auxiliaryInfo: nil)
            defer { context.endTransparencyLayer() }
            context.setFillColor(CGColor(gray: 0, alpha: 1))
            context.setStrokeColor(CGColor(gray: 0, alpha: 1))
            context.setLineCap(.round)
            context.setLineJoin(.round)

            switch icon {
            case .summit: draw_summit(context, running: running, proxy: proxy)
            case .scout: draw_scout(context, awake: running || proxy, proxy: proxy)
            case .swell: draw_swell(context, running: running, proxy: proxy)
            }
            if proxy { draw_badge(context, icon: icon, running: running) }
            return true
        }
        image.isTemplate = true
        return image
    }

    private static func draw_summit(_ context: CGContext, running: Bool, proxy: Bool) {
        let left = CGPoint(x: proxy ? 4 : 4.5, y: 14)
        let top = CGPoint(x: proxy ? 11 : 12, y: 4)
        let right = proxy ? badge : CGPoint(x: 19.5, y: 14)
        context.setLineWidth(running ? 2.7 : 2)
        context.addLines(between: [left, top, right])
        context.strokePath()
        for point in [left, top, right] { context.dot(point, radius: 3.5) }
        if !running {
            context.setBlendMode(.clear)
            for point in [left, top, right] { context.dot(point, radius: 1.85) }
        }
    }

    private static func draw_scout(_ context: CGContext, awake: Bool, proxy: Bool) {
        context.saveGState()
        if proxy {
            // Fit the open eyes above and to the left of the badge in both proxy states.
            context.translateBy(x: -1.25, y: -0.25)
            context.scaleBy(x: 0.8, y: 0.8)
        }
        context.move(to: CGPoint(x: 4, y: 6.7))
        context.addCurve(to: CGPoint(x: 4, y: 2), control1: CGPoint(x: 3.8, y: 5),
                         control2: CGPoint(x: 3.3, y: 2))
        context.addQuadCurve(to: CGPoint(x: 8.25, y: 4), control: CGPoint(x: 5.3, y: 2.1))
        context.addQuadCurve(to: CGPoint(x: 15.75, y: 4), control: CGPoint(x: 12, y: 2.9))
        context.addQuadCurve(to: CGPoint(x: 20, y: 2), control: CGPoint(x: 18.7, y: 2.1))
        context.addCurve(to: CGPoint(x: 20, y: 6.7), control1: CGPoint(x: 20.7, y: 2),
                         control2: CGPoint(x: 20.2, y: 5))
        context.addQuadCurve(to: CGPoint(x: 21, y: 10.3), control: CGPoint(x: 21, y: 8.7))
        context.addCurve(to: CGPoint(x: 12, y: 16.1), control1: CGPoint(x: 21, y: 14.2),
                         control2: CGPoint(x: 17, y: 16.1))
        context.addCurve(to: CGPoint(x: 3, y: 10.3), control1: CGPoint(x: 7, y: 16.1),
                         control2: CGPoint(x: 3, y: 14.2))
        context.addQuadCurve(to: CGPoint(x: 4, y: 6.7), control: CGPoint(x: 3, y: 8.7))
        context.closePath()
        context.setLineWidth(1.8)
        context.drawPath(using: awake ? .fillStroke : .stroke)

        if awake {
            context.setBlendMode(.clear)
            context.setLineWidth(2.25)
            for x in [8.5, proxy ? 14.5 : 15.5] {
                context.move(to: CGPoint(x: x, y: 8.25))
                context.addLine(to: CGPoint(x: x, y: 10.75))
            }
        } else {
            for x in [8.5, 15.5] {
                context.move(to: CGPoint(x: x - 1, y: 10))
                context.addLine(to: CGPoint(x: x + 1, y: 10))
            }
        }
        context.strokePath()
        context.restoreGState()
    }

    private static func draw_swell(_ context: CGContext, running: Bool, proxy: Bool) {
        context.saveGState()
        defer { context.restoreGState() }
        context.translateBy(x: proxy ? 8.5 : 12, y: proxy ? 8.5 : 9)
        context.rotate(by: -35 * .pi / 180)

        let globe = CGRect(x: -8, y: -8, width: 16, height: 16)
        if running {
            context.fillEllipse(in: globe)
            context.setBlendMode(.clear)
        } else {
            context.setLineWidth(2)
            context.strokeEllipse(in: globe.insetBy(dx: 1, dy: 1))
        }
        context.setLineWidth(running ? 1.6 : 2)
        let span: CGFloat = running ? 9 : 7
        for y: CGFloat in running ? [-4, 0, 4] : [0] {
            context.move(to: CGPoint(x: -span, y: y))
            context.addCurve(to: CGPoint(x: span, y: y), control1: CGPoint(x: -1, y: y - 4),
                             control2: CGPoint(x: 1, y: y + 4))
        }
        context.strokePath()
    }

    private static func draw_split(_ context: CGContext, running: Bool, proxy: Bool) {
        let source = proxy ? CGPoint(x: 11.75, y: 12.25) : CGPoint(x: 12, y: 14.25)
        let tip_y: CGFloat = 1.75
        let arm: CGFloat = proxy ? 5.5 : 7
        let head: CGFloat = proxy ? 3.5 : 4.5
        let fork = CGPoint(x: source.x, y: tip_y + arm)
        let running_width: CGFloat = proxy ? 2.25 : 2.5
        let stopped_width: CGFloat = proxy ? 1.65 : 1.8
        context.setLineWidth(running ? running_width : stopped_width)
        context.move(to: source)
        context.addLine(to: fork)
        for side: CGFloat in [-1, 1] {
            let tip = CGPoint(x: source.x + side * arm, y: tip_y)
            context.move(to: fork)
            context.addLine(to: tip)
            context.move(to: CGPoint(x: tip.x - side * head, y: tip.y))
            context.addLine(to: tip)
            context.addLine(to: CGPoint(x: tip.x, y: tip.y + head))
        }
        context.strokePath()
        context.dot(source, radius: proxy ? 2.875 : 3.25)
        if !running {
            context.setBlendMode(.clear)
            context.dot(source, radius: proxy ? 1.5 : 1.7)
        }
    }

    private static func draw_badge(_ context: CGContext, icon: AppIcon, running: Bool) {
        let radius: CGFloat = 5.5
        // Summit's slope connects directly to the badge.
        if icon != .summit {
            context.setBlendMode(.clear)
            context.dot(badge, radius: radius + 1)
        }
        context.setBlendMode(.normal)
        context.dot(badge, radius: radius)
        context.setBlendMode(.clear)
        context.translateBy(x: badge.x, y: badge.y)
        context.setLineWidth(1.8)
        if running {
            context.addLines(between: [CGPoint(x: -3, y: 0), CGPoint(x: -1, y: 2.1),
                                       CGPoint(x: 3.1, y: -2)])
        } else {
            // The core stopped with system proxy settings still to restore.
            context.dot(CGPoint(x: 0, y: 3), radius: 1)
            context.addLines(between: [CGPoint(x: 0, y: -3), CGPoint(x: 0, y: 0.25)])
        }
        context.strokePath()
    }
}

private extension CGContext {
    func dot(_ center: CGPoint, radius: CGFloat) {
        fillEllipse(in: CGRect(x: center.x - radius, y: center.y - radius,
                               width: radius * 2, height: radius * 2))
    }
}
