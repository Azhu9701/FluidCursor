import Foundation
import CoreGraphics
import ApplicationServices

enum FluidInputTest {
    static func run() -> Int32 {
        print("axTrusted=\(AXIsProcessTrusted())")
        guard AXIsProcessTrusted() else {
            print("RESULT: NOT_TRUSTED（需要在 系统设置→隐私与安全性→辅助功能 勾选 FluidCursor）")
            return 2
        }
        let tap = MouseTap()
        let lock = NSLock()
        var count = 0
        var lastX: Float = -1
        tap.onSample = { x, _, _ in
            lock.lock()
            count += 1
            lastX = x
            lock.unlock()
        }
        guard tap.start() else {
            print("RESULT: TAP_CREATE_FAILED")
            return 3
        }
        Thread.sleep(forTimeInterval: 0.4)
        let origin = CGEvent(source: nil)?.location ?? CGPoint(x: 600, y: 600)
        for i in 0..<200 {
            let t = Double(i) / 200.0
            let p = CGPoint(x: origin.x + sin(t * 6.28318) * 180.0,
                            y: origin.y + cos(t * 6.28318) * 90.0)
            if let e = CGEvent(mouseEventSource: nil, mouseType: .mouseMoved, mouseCursorPosition: p, mouseButton: .left) {
                e.post(tap: .cghidEventTap)
            }
            usleep(2000)
        }
        Thread.sleep(forTimeInterval: 0.3)
        lock.lock()
        let total = count
        let lx = lastX
        lock.unlock()
        print("samples=\(total) lastX=\(lx)")
        if total > 50 {
            print("RESULT: INPUT_TAP_OK")
            return 0
        }
        print("RESULT: NO_SAMPLES")
        return 4
    }
}
