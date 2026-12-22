import AppKit
import SwiftUI

/// Everything the live displays show at one moment.
struct MeterFrame {
    var levels: [Float] = [0, 0, 0, 0]      // input L, R, output L, R; linear
    var now = MeterFrame.empty
    var held = MeterFrame.empty             // recent peaks: they stay 1.5 s, then drop
    var beat = -1

    static let empty: FCReadings = {
        let s = Float(FC_SILENCE)
        return FCReadings(momentary: s, momentaryMax: s, shortTerm: s, integrated: s, lra: 0, vu: (s, s), ppm: (s, s),
                          ppmMax: (s, s), truePeak: (s, s), truePeakMax: (s, s))
    }()
}

protocol MeterClient: AnyObject {
    /// Runs on the hub's queue inside a CATransaction.
    func render(_ frame: MeterFrame)
}

/// Reads the meters 60 times a second and moves the bars' layers from its own queue.
/// The main thread takes no part, so menus, plug-in windows or saving cannot make the meters stutter.
final class MeterHub: @unchecked Sendable {
    private struct Weak { weak var client: MeterClient? }

    private let engine: FCEngine
    private let queue = DispatchQueue(label: "com.finalcat.router.meters", qos: .userInteractive)
    // All below: only on `queue`.
    private var clients: [Weak] = []
    private var timer: DispatchSourceTimer?
    private var frame = MeterFrame()
    private var last = 0.0
    private var heldAt = [Double](repeating: 0, count: 5)
    private(set) var ticks = 0

    init(engine: FCEngine) { self.engine = engine }

    func add(_ client: MeterClient) {
        queue.async {
            self.clients.removeAll { $0.client == nil }
            self.clients.append(Weak(client: client))
            self.show([client])
        }
    }

    func start() {
        queue.async {
            guard self.timer == nil else { return }
            self.last = CACurrentMediaTime()
            let t = DispatchSource.makeTimerSource(flags: .strict, queue: self.queue)
            t.schedule(deadline: .now(), repeating: 1.0 / 60, leeway: .milliseconds(1))
            t.setEventHandler { [weak self] in self?.tick() }
            t.resume()
            self.timer = t
        }
    }

    /// The bars drop; the integrated value, LRA and maxima stay readable.
    func stop() {
        queue.async {
            self.timer?.cancel()
            self.timer = nil
            let s = Float(FC_SILENCE)
            self.frame.levels = [0, 0, 0, 0]
            self.frame.now.momentary = s
            self.frame.now.shortTerm = s
            self.frame.now.vu = (s, s)
            self.frame.now.ppm = (s, s)
            self.frame.now.truePeak = (s, s)
            self.frame.held = MeterFrame.empty
            self.frame.beat = -1
            self.show(self.clients.compactMap(\.client))
        }
    }

    func clear() { display(MeterFrame()) }

    func display(_ f: MeterFrame) {
        queue.async {
            self.frame = f
            self.show(self.clients.compactMap(\.client))
        }
    }

    func countTicks() -> Int { queue.sync { ticks } }

    private func tick() {
        ticks += 1
        let now = CACurrentMediaTime(), dt = min(now - last, 0.25)
        last = now
        var peaks: [Float] = [0, 0, 0, 0]
        engine.takePeaks(&peaks)
        let fall = Float(pow(10, -39 * dt / 20))
        for i in 0..<4 {
            let old = frame.levels[i] * fall
            frame.levels[i] = max(peaks[i], old < 0.0005 ? 0 : old)
        }
        let r = engine.readings()
        frame.now = r
        hold(0, \.momentary, r, now)
        hold(1, \.vu.0, r, now)
        hold(2, \.vu.1, r, now)
        hold(3, \.ppm.0, r, now)
        hold(4, \.ppm.1, r, now)
        frame.beat = engine.metronomeBeat()
        show(clients.compactMap(\.client))
    }

    private func hold(_ i: Int, _ path: WritableKeyPath<FCReadings, Float>, _ r: FCReadings, _ now: Double) {
        guard r[keyPath: path] >= frame.held[keyPath: path] || now - heldAt[i] > 1.5 else { return }
        frame.held[keyPath: path] = r[keyPath: path]
        heldAt[i] = now
    }

    private func show(_ list: [MeterClient]) {
        guard !list.isEmpty else { return }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        list.forEach { $0.render(frame) }
        CATransaction.commit()
        CATransaction.flush()   // this queue has no run loop to do it
    }
}

/// One horizontal scale. `zero` starts the red zone.
struct MeterScale {
    let low: Double, high: Double, major: Double, minor: Double, zero: Double?

    static let loudness = MeterScale(low: -59, high: -5, major: 9, minor: 1, zero: nil)
    static let level = MeterScale(low: -40, high: 5, major: 5, minor: 1, zero: nil)
    static let truePeak = MeterScale(low: -40, high: 5, major: 5, minor: 1, zero: 0)

    func part(_ v: Double) -> Double { min(max((v - low) / (high - low), 0), 1) }
}

struct MeterRow {
    var label = ""
    var value: (MeterFrame) -> Float
    var hold: ((MeterFrame) -> Float)?      // orange marker
    var mark: ((MeterFrame) -> Float)?      // cyan marker
}

enum MeterColor {
    static let gold = CGColor(red: 0.784, green: 0.635, blue: 0.396, alpha: 1)
    static let goldLight = CGColor(red: 0.89, green: 0.76, blue: 0.53, alpha: 1)
    static let goldDark = CGColor(red: 0.58, green: 0.45, blue: 0.25, alpha: 1)
    static let orange = CGColor(red: 1, green: 0.416, blue: 0.227, alpha: 1)
    static let cyan = CGColor(red: 0.35, green: 0.85, blue: 0.95, alpha: 1)
    static let red = CGColor(red: 1, green: 0.27, blue: 0.23, alpha: 1)
    static let track = CGColor(gray: 1, alpha: 0.1)
}

/// Shared by the renderers: the layer tree and the size, guarded because layout runs on the main thread.
class LayerRenderer: MeterClient, @unchecked Sendable {
    let root = CALayer()
    fileprivate let lock = NSLock()
    fileprivate var size = CGSize.zero
    fileprivate var lastFrame = MeterFrame()

    init() { root.isGeometryFlipped = true }

    final func resize(_ s: CGSize, scale: CGFloat) {
        lock.lock()
        defer { lock.unlock() }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        size = s
        arrange(scale)
        update(lastFrame)
        CATransaction.commit()
    }

    final func render(_ frame: MeterFrame) {
        lock.lock()
        defer { lock.unlock() }
        lastFrame = frame
        if size.width > 0 { update(frame) }
    }

    fileprivate func arrange(_ scale: CGFloat) {}
    fileprivate func update(_ f: MeterFrame) {}
}

/// Header line with a readout, then a scale with one bar per row.
final class BarsRenderer: LayerRenderer, @unchecked Sendable {
    static let header: CGFloat = 18, ticks: CGFloat = 15, rowHeight: CGFloat = 11, left: CGFloat = 14, right: CGFloat = 12

    private let scale: MeterScale?
    private let unit: String
    private let rows: [MeterRow]
    private let readout: (MeterFrame) -> (Float, CGColor)
    private let grid = CALayer()
    private let text = CATextLayer()
    private var bars: [CAGradientLayer] = [], holds: [CALayer] = [], marks: [CALayer] = []
    private var shown = "", shownAt = 0.0

    init(scale: MeterScale?, unit: String, rows: [MeterRow], readout: @escaping (MeterFrame) -> (Float, CGColor)) {
        self.scale = scale
        self.unit = unit
        self.rows = rows
        self.readout = readout
        super.init()
        root.addSublayer(grid)
        for row in rows {
            let bar = CAGradientLayer()
            bar.colors = [MeterColor.goldLight, MeterColor.goldDark]
            let hold = CALayer(), mark = CALayer()
            hold.backgroundColor = MeterColor.orange
            mark.backgroundColor = MeterColor.cyan
            hold.isHidden = row.hold == nil
            mark.isHidden = row.mark == nil
            [bar, hold, mark].forEach(root.addSublayer)
            bars.append(bar)
            holds.append(hold)
            marks.append(mark)
        }
        text.font = NSFont.monospacedDigitSystemFont(ofSize: 13, weight: .semibold)
        text.fontSize = 13
        text.alignmentMode = .right
        root.addSublayer(text)
    }

    var height: CGFloat { Self.header + (scale == nil ? 0 : Self.ticks + 1 + CGFloat(rows.count) * Self.rowHeight) }

    private var width: CGFloat { max(size.width - Self.left - Self.right, 0) }
    private func x(_ v: Double, _ s: MeterScale) -> CGFloat { Self.left + width * s.part(v) }
    private func y(_ row: Int) -> CGFloat { Self.header + Self.ticks + CGFloat(row) * Self.rowHeight + 1.5 }

    override fileprivate func arrange(_ contentsScale: CGFloat) {
        grid.frame = CGRect(origin: .zero, size: size)
        grid.contentsScale = contentsScale
        // The scale is a picture drawn once per size; only bars and markers move.
        let image = NSImage(size: size, flipped: true) { [self] _ in
            drawGrid()
            return true
        }
        grid.contents = image.layerContents(forContentsScale: contentsScale)
        text.contentsScale = contentsScale
        text.frame = CGRect(x: size.width - 104, y: 0, width: 68, height: 17)
        shownAt = 0
    }

    override fileprivate func update(_ f: MeterFrame) {
        let (value, color) = readout(f)
        let s = value <= -100 ? "−∞" : String(format: "%.1f", value), t = CACurrentMediaTime()
        if s != shown, t - shownAt > 0.1 {
            text.string = s
            shown = s
            shownAt = t
        }
        text.foregroundColor = color
        guard let scale else { return }
        for (i, row) in rows.enumerated() {
            let top = y(i), end = x(Double(row.value(f)), scale)
            bars[i].frame = CGRect(x: Self.left, y: top, width: max(end - Self.left, 0), height: 8)
            place(holds[i], row.hold?(f), top, scale)
            place(marks[i], row.mark?(f), top, scale)
        }
    }

    private func place(_ layer: CALayer, _ v: Float?, _ top: CGFloat, _ s: MeterScale) {
        guard let v, Double(v) > s.low else { return layer.isHidden = true }
        layer.isHidden = false
        layer.frame = CGRect(x: x(Double(v), s) - 1.5, y: top, width: 3, height: 8)
    }

    private func drawGrid() {
        func put(_ s: String, _ font: NSFont, at p: CGPoint, centered: Bool = true) {
            let a = NSAttributedString(string: s, attributes: [.font: font, .foregroundColor: NSColor(white: 1, alpha: 0.55)])
            let b = a.size()
            a.draw(at: CGPoint(x: centered ? p.x - b.width / 2 : p.x, y: p.y - b.height / 2))
        }
        put(unit, .systemFont(ofSize: 10), at: CGPoint(x: size.width - 30, y: 9), centered: false)
        guard let scale else { return }
        let top = Self.header + Self.ticks
        let area = CGRect(x: Self.left, y: top, width: width, height: CGFloat(rows.count) * Self.rowHeight + 0.5)
        NSColor.black.setFill()
        area.fill()
        if let zero = scale.zero {
            NSColor(red: 0.42, green: 0.04, blue: 0.03, alpha: 1).setFill()
            CGRect(x: x(zero, scale), y: top, width: area.maxX - x(zero, scale), height: area.height).fill()
        }
        for v in stride(from: scale.low, through: scale.high, by: scale.minor) {
            let major = (v - scale.low).truncatingRemainder(dividingBy: scale.major) == 0
            NSColor(white: 1, alpha: major ? 0.28 : 0.09).setFill()
            CGRect(x: x(v, scale) - 0.25, y: major ? top - 3 : top, width: 0.5, height: area.maxY - (major ? top - 3 : top)).fill(using: .sourceOver)
            if major { put(v > 0 ? "+\(Int(v))" : "\(Int(v))", .systemFont(ofSize: 9), at: CGPoint(x: x(v, scale), y: Self.header + 5)) }
        }
        for (i, row) in rows.enumerated() where !row.label.isEmpty {
            put(row.label, .systemFont(ofSize: 8, weight: .bold), at: CGPoint(x: 6, y: y(i) + 4))
        }
        NSColor(white: 1, alpha: 0.3).setStroke()
        let border = NSBezierPath(rect: area)
        border.lineWidth = 0.5
        border.stroke()
    }
}

/// The two thin level bars in the main window.
final class MiniRenderer: LayerRenderer, @unchecked Sendable {
    private let first: Int
    private let tracks = [CALayer(), CALayer()], bars = [CALayer(), CALayer()]

    init(first: Int) {
        self.first = first
        super.init()
        for i in 0..<2 {
            tracks[i].backgroundColor = MeterColor.track
            tracks[i].cornerRadius = 2
            tracks[i].masksToBounds = true
            tracks[i].addSublayer(bars[i])
            root.addSublayer(tracks[i])
        }
    }

    override fileprivate func arrange(_ scale: CGFloat) {
        for i in 0..<2 { tracks[i].frame = CGRect(x: 0, y: CGFloat(i) * 7, width: size.width, height: 4) }
    }

    override fileprivate func update(_ f: MeterFrame) {
        for i in 0..<2 {
            let level = Double(f.levels[first + i]), db = level > 0 ? 20 * log10(level) : -60
            bars[i].frame = CGRect(x: 0, y: 0, width: size.width * min(max((db + 60) / 60, 0), 1), height: 4)
            bars[i].backgroundColor = db > -0.5 ? MeterColor.red : db > -6 ? MeterColor.orange : MeterColor.gold
        }
    }
}

/// One dot per beat; the sounding one lights up.
final class BeatRenderer: LayerRenderer, @unchecked Sendable {
    private var dots: [CALayer] = []

    func setBeats(_ n: Int) {
        lock.lock()
        defer { lock.unlock() }
        guard n != dots.count else { return }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        dots.forEach { $0.removeFromSuperlayer() }
        dots = (0..<n).map { _ in
            let d = CALayer()
            d.cornerRadius = 4
            root.addSublayer(d)
            return d
        }
        arrange(1)
        update(lastFrame)
        CATransaction.commit()
    }

    override fileprivate func arrange(_ scale: CGFloat) {
        for (i, d) in dots.enumerated() {
            d.frame = CGRect(x: size.width - CGFloat(dots.count - i) * 13 + 5, y: (size.height - 8) / 2, width: 8, height: 8)
        }
    }

    override fileprivate func update(_ f: MeterFrame) {
        for (i, d) in dots.enumerated() {
            d.backgroundColor = i == f.beat ? (i == 0 ? MeterColor.orange : MeterColor.goldLight) : MeterColor.track
        }
    }
}

final class LayerHostView: NSView {
    private let renderer: LayerRenderer

    init(_ renderer: LayerRenderer) {
        self.renderer = renderer
        super.init(frame: .zero)
        layer = renderer.root       // set before wantsLayer: the view hosts our layer tree
        wantsLayer = true
    }

    override var isFlipped: Bool { true }

    required init?(coder: NSCoder) { fatalError("not used") }

    override func layout() {
        super.layout()
        renderer.resize(bounds.size, scale: window?.backingScaleFactor ?? 2)
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        needsLayout = true
    }
}

struct LiveBars: NSViewRepresentable {
    let hub: MeterHub
    let make: () -> LayerRenderer

    func makeNSView(context: Context) -> LayerHostView {
        let r = make()
        hub.add(r)
        return LayerHostView(r)
    }

    func updateNSView(_ v: LayerHostView, context: Context) {}
}

struct BeatDots: NSViewRepresentable {
    let hub: MeterHub
    let beats: Int

    func makeCoordinator() -> BeatRenderer { BeatRenderer() }

    func makeNSView(context: Context) -> LayerHostView {
        hub.add(context.coordinator)
        return LayerHostView(context.coordinator)
    }

    func updateNSView(_ v: LayerHostView, context: Context) { context.coordinator.setBeats(beats) }
}
