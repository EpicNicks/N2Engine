import Foundation

@objc(DemoStats) public final class DemoStats: NSObject {
    @objc public func name() -> String { ["Swift", "stats"].joined(separator: " ") }
}
