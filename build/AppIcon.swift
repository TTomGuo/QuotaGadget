import CoreGraphics
import Foundation
import ImageIO

// Render the macOS master in sRGB. The gauge and jewel use the 100-unit
// coordinate system from icons.ps1, inside the Finder icon's inset tile.
let space = CGColorSpace(name: CGColorSpace.sRGB)!
let context = CGContext(data: nil, width: 1024, height: 1024, bitsPerComponent: 8,
                        bytesPerRow: 0, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
context.clear(CGRect(x: 0, y: 0, width: 1024, height: 1024))
context.translateBy(x: 100, y: 924)
context.scaleBy(x: 8.24, y: -8.24)

func point(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x, y: y) }
func color(_ rgb: Int) -> CGColor {
    CGColor(srgbRed: CGFloat(rgb >> 16) / 255, green: CGFloat((rgb >> 8) & 255) / 255,
            blue: CGFloat(rgb & 255) / 255, alpha: 1)
}
func gradient(_ colors: [Int], _ stops: [CGFloat], from: CGPoint, to: CGPoint) {
    let fill = CGGradient(colorsSpace: space, colors: colors.map(color) as CFArray, locations: stops)!
    context.drawLinearGradient(fill, start: from, end: to, options: [])
}

let tile = CGRect(x: 0, y: 0, width: 100, height: 100)
let radius: CGFloat = 185 / 8.24
context.addPath(CGPath(roundedRect: tile, cornerWidth: radius, cornerHeight: radius, transform: nil))
context.clip()
let angle = CGFloat.pi * 65 / 180
let reach = 50 * (cos(angle) + sin(angle))
let dx = reach * cos(angle), dy = reach * sin(angle)
gradient([0x253149, 0x141821], [0, 1], from: point(50 - dx, 50 - dy), to: point(50 + dx, 50 + dy))

let start = CGFloat.pi * 135 / 180
func arc(_ sweep: CGFloat) {
    context.addArc(center: point(50, 50), radius: 35, startAngle: start,
                   endAngle: start + sweep * .pi / 180, clockwise: false)
}
context.setLineWidth(7)
context.setLineCap(.round)
context.setStrokeColor(gray: 1, alpha: 46 / 255.0)
arc(270)
context.strokePath()
context.saveGState()
arc(202.5)
context.replacePathWithStrokedPath()
context.clip()
gradient([0x2563EB, 0x38BDF8, 0xBAE6FD], [0, 0.55, 1], from: point(0, 50), to: point(100, 50))
context.restoreGState()

context.move(to: point(48.58, 28.33))
context.addCurve(to: point(33, 49.58), control1: point(47.74, 41.76), control2: point(42.55, 48.85))
context.addLine(to: point(33, 52.42))
context.addCurve(to: point(48.58, 73.67), control1: point(42.55, 53.15), control2: point(47.74, 60.24))
context.addLine(to: point(51.42, 73.67))
context.addCurve(to: point(67, 52.42), control1: point(52.26, 60.24), control2: point(57.45, 53.15))
context.addLine(to: point(67, 49.58))
context.addCurve(to: point(51.42, 28.33), control1: point(57.45, 48.85), control2: point(52.26, 41.76))
context.closePath()
context.setFillColor(gray: 1, alpha: 1)
context.fillPath()

let output = URL(fileURLWithPath: CommandLine.arguments[1]) as CFURL
let destination = CGImageDestinationCreateWithURL(output, "public.png" as CFString, 1, nil)!
CGImageDestinationAddImage(destination, context.makeImage()!, nil)
guard CGImageDestinationFinalize(destination) else { fatalError("Could not write macOS icon master") }
