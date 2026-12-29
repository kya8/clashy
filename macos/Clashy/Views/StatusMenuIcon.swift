import AppKit

enum StatusMenuIcon {
    static func image(_ icon: AppIcon, running: Bool, proxy: Bool, tun: Bool) -> NSImage {
        let image = NSImage(size: NSSize(width: 24, height: 18), flipped: true) { _ in
            guard let context = NSGraphicsContext.current?.cgContext else { return false }
            // Keep the cutouts transparent so the menu bar can tint the whole mark.
            context.beginTransparencyLayer(auxiliaryInfo: nil)
            defer { context.endTransparencyLayer() }
            context.setFillColor(CGColor(gray: 0, alpha: 1))
            context.setStrokeColor(CGColor(gray: 0, alpha: 1))
            context.setLineCap(.round)
            context.setLineJoin(.round)

            let tunnel = running && tun
            let compact = proxy || tunnel
            let stacked = proxy && tunnel
            context.saveGState()
            if stacked {
                // Fit both marks to the right without widening the menu item.
                context.translateBy(x: 0, y: 1.8)
                context.scaleBy(x: 0.9, y: 0.9)
            }
            switch icon {
            case .scout: draw_scout(context, awake: running || proxy, compact: compact)
            case .summit: draw_summit(context, running: running, compact: compact)
            case .crest: draw_crest(context, running: running, compact: compact)
            case .tidepool: draw_tidepool(context, running: running, compact: compact)
            }
            context.restoreGState()

            if stacked {
                draw_badge(context, .tun, at: CGPoint(x: 20, y: 4.25), scale: 0.75)
                draw_badge(context, .proxy, at: CGPoint(x: 20, y: 13.5), scale: 0.75)
            } else if compact {
                let badge: Badge = tunnel ? .tun : running ? .proxy : .warning
                draw_badge(context, badge, at: CGPoint(x: 18.25, y: 12))
            }
            return true
        }
        image.isTemplate = true
        return image
    }

    private static func draw_summit(_ context: CGContext, running: Bool, compact: Bool) {
        context.dot(CGPoint(x: compact ? 14.5 : 18.25, y: compact ? 2.65 : 3.3),
                    radius: compact ? 1.95 : 2.2)
        if compact { context.scaleBy(x: 0.74, y: 0.89) }
        context.setLineWidth(compact ? 2.1 : 1.85)
        let mode: CGPathDrawingMode = running ? .fillStroke : .stroke
        let foot = CGPoint(x: 2.25, y: 13.6)
        let ridge = CGPoint(x: 6.9, y: 15.25)

        context.move(to: foot)
        context.addLine(to: CGPoint(x: 8.35, y: 3.75))
        context.addQuadCurve(to: CGPoint(x: 10.65, y: 3.75), control: CGPoint(x: 9.5, y: 1.9))
        if running {
            // Leave a diagonal gap between the two filled peaks.
            context.addLine(to: CGPoint(x: 12.15, y: compact ? 5.75 : 6.1))
            context.addLine(to: CGPoint(x: 2.7, y: compact ? 14.2 : 14.7))
            context.addQuadCurve(to: foot, control: CGPoint(x: 1.35, y: 15.7))
        } else {
            context.addLine(to: CGPoint(x: 14, y: 9))
            context.addLine(to: ridge)
            context.addLine(to: CGPoint(x: 3, y: 15.25))
            context.addQuadCurve(to: foot, control: CGPoint(x: 1.25, y: 15.25))
        }
        context.closePath()
        context.drawPath(using: mode)

        context.move(to: ridge)
        context.addLine(to: CGPoint(x: 15.5, y: 7.7))
        context.addQuadCurve(to: CGPoint(x: 17.6, y: 8), control: CGPoint(x: 16.7, y: 6.65))
        context.addLine(to: CGPoint(x: 21.75, y: 13.6))
        context.addQuadCurve(to: CGPoint(x: 21, y: 15.25), control: CGPoint(x: 23, y: 15.25))
        context.closePath()
        context.drawPath(using: mode)
    }

    private static func draw_scout(_ context: CGContext, awake: Bool, compact: Bool) {
        if compact {
            // Fit the open eyes above and to the left of the badge.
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
            for x in [8.5, compact ? 14.5 : 15.5] {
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
    }

    private static func draw_crest(_ context: CGContext, running: Bool, compact: Bool) {
        if compact {
            context.translateBy(x: -1.85, y: -0.1)
            context.scaleBy(x: 0.84, y: 0.94)
        }
        context.move(to: CGPoint(x: 12.15, y: 1.65))
        context.addCurve(to: CGPoint(x: 17.9, y: 5.8), control1: CGPoint(x: 15.55, y: 1.65),
                         control2: CGPoint(x: 17.9, y: 3.55))
        context.addCurve(to: CGPoint(x: 15.55, y: 6.65), control1: CGPoint(x: 17.9, y: 7.9),
                         control2: CGPoint(x: 16.05, y: 8.05))
        context.addCurve(to: CGPoint(x: 9.45, y: 9.1), control1: CGPoint(x: 14.6, y: 4.05),
                         control2: CGPoint(x: 9.45, y: 5.35))
        context.addCurve(to: CGPoint(x: 13.8, y: 12.65), control1: CGPoint(x: 9.45, y: 11.5),
                         control2: CGPoint(x: 11.45, y: 12.65))
        context.addCurve(to: CGPoint(x: 18.9, y: 10.9), control1: CGPoint(x: 16.1, y: 12.65),
                         control2: CGPoint(x: 17.45, y: 12.15))
        context.addCurve(to: CGPoint(x: 20, y: 11.7), control1: CGPoint(x: 19.85, y: 10.05),
                         control2: CGPoint(x: 20.7, y: 10.15))
        context.addCurve(to: CGPoint(x: 12, y: 16.4), control1: CGPoint(x: 18.65, y: 15.05),
                         control2: CGPoint(x: 15.4, y: 16.4))
        context.addCurve(to: CGPoint(x: 3.75, y: 9.1), control1: CGPoint(x: 7, y: 16.4),
                         control2: CGPoint(x: 3.75, y: 13.5))
        context.addCurve(to: CGPoint(x: 12.15, y: 1.65), control1: CGPoint(x: 3.75, y: 4.8),
                         control2: CGPoint(x: 7.25, y: 1.65))
        context.closePath()
        context.setLineWidth(compact ? 1.8 : 1.7)
        context.drawPath(using: running ? .fillStroke : .stroke)

        if running {
            context.setBlendMode(.clear)
            context.setLineWidth(1.6)
            context.move(to: CGPoint(x: 4.6, y: 15.3))
            context.addCurve(to: CGPoint(x: 13.8, y: 11), control1: CGPoint(x: 7.4, y: 11.7),
                             control2: CGPoint(x: 10.6, y: 11))
            context.strokePath()
        }
    }

    private static func draw_tidepool(_ context: CGContext, running: Bool, compact: Bool) {
        context.translateBy(x: compact ? 8.6 : 12, y: compact ? 8.5 : 9)
        let window = CGRect(x: -8.1, y: -8.1, width: 16.2, height: 16.2)
        if running {
            context.fillEllipse(in: window)
            context.setBlendMode(.clear)
        } else {
            context.setLineWidth(1.8)
            context.strokeEllipse(in: window.insetBy(dx: 0.9, dy: 0.9))
        }
        context.dot(CGPoint(x: -2.35, y: -2.65), radius: running ? 2.05 : 1.8)
        if !running {
            context.addEllipse(in: window)
            context.clip()
        }
        context.setLineWidth(running ? 1.7 : 1.8)
        context.move(to: CGPoint(x: -8.8, y: 3.4))
        context.addCurve(to: CGPoint(x: 8.65, y: -5.8), control1: CGPoint(x: -2.8, y: -2),
                         control2: CGPoint(x: 1.5, y: 7.95))
        if running {
            context.move(to: CGPoint(x: -5.75, y: 7.95))
            context.addCurve(to: CGPoint(x: 1.82, y: 1.65), control1: CGPoint(x: -4, y: 4.92),
                             control2: CGPoint(x: -1.85, y: 2.78))
        }
        context.strokePath()
    }

    private enum Badge { case tun, proxy, warning }

    private static func draw_badge(_ context: CGContext, _ badge: Badge, at center: CGPoint, scale: CGFloat = 1) {
        context.saveGState()
        defer { context.restoreGState() }
        context.translateBy(x: center.x, y: center.y)
        context.scaleBy(x: scale, y: scale)
        let shape = badge == .tun
            ? CGPath(roundedRect: CGRect(x: -5.25, y: -5.25, width: 10.5, height: 10.5),
                     cornerWidth: 2.75, cornerHeight: 2.75, transform: nil)
            : CGPath(ellipseIn: CGRect(x: -5.5, y: -5.5, width: 11, height: 11), transform: nil)
        context.setBlendMode(.clear)
        context.setLineWidth(2 / scale)
        context.addPath(shape)
        context.drawPath(using: .fillStroke)
        context.setBlendMode(.normal)
        context.addPath(shape)
        context.fillPath()
        context.setBlendMode(.clear)
        context.setLineWidth(badge == .tun ? 2.1 : 1.8)
        switch badge {
        case .tun:
            context.move(to: CGPoint(x: -2.4, y: -2.25))
            context.addLine(to: CGPoint(x: 2.4, y: -2.25))
            context.move(to: CGPoint(x: 0, y: -2.25))
            context.addLine(to: CGPoint(x: 0, y: 2.5))
        case .proxy:
            context.addLines(between: [CGPoint(x: -3, y: 0), CGPoint(x: -1, y: 2.1),
                                       CGPoint(x: 3.1, y: -2)])
        case .warning:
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
